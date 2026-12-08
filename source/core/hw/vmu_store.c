/* The VMU's card file: boot load and save rules (see vmu_store.h). */
#include "core/hw/vmu_store.h"
#include "core/hw/vmu.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

/* What VS_TMP holds, as far as this session knows. */
enum {
    TMP_UNKNOWN, /* not written by this session, or renamed to VS_BIN since */
    TMP_DONE,    /* this session's complete image (tmp_hash), read back */
    TMP_FAILED,  /* this session's write failed or read back wrong: no card in it */
};

static struct {
    const VmuStoreIo *io;
    int rw, status;
    int disk_exists;   /* VS_BIN as this session last saw it: exists, with this hash */
    u32 disk_hash;
    int bak_at_boot;   /* io->read(VS_BAK, NULL) at boot */
    int backup_done;
    int bak_tried;     /* this session wrote VS_BAK: one there now may be its own failed write */
    int tmp;           /* TMP_* */
    u32 tmp_hash;
    u32 saved_writes, last_writes, last_change;
    u32 fails, next_try;
    int gave_up, cut_logged;
    /* vmu_store_close_step: a save was under way when the close was asked (it answered VS_CLOSE_WAIT once). From then
     * on only that save, ended by its own FAT block, may be written (vmu_store_close_step's rule 1). */
    int close_wait, quiet_logged;
    int copied; /* vmu_store_copy has made this session's copy */
} s;

static void say(int alert, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(int alert, const char *fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (s.io && s.io->log) s.io->log(alert, b);
}
static const char *nm(int f) { return s.io->name(f); }

int vmu_store_status(void) { return s.status; }
int vmu_store_rw(void) { return s.rw; }

int vmu_store_open(const VmuStoreIo *io, int rw) {
    memset(&s, 0, sizeof s);
    s.io = io;
    s.bak_at_boot = VS_ERROR;
    u8 *buf = (u8 *)malloc(VMU_SIZE);
    if (!buf) {
        say(1, "out of memory: memory card unplugged, NOTHING IS SAVED this session");
        vmu_plug(0);
        s.status = VS_ST_OFF;
        return VS_OPEN_UNUSABLE;
    }
    int res, r = io->read(VS_BIN, buf), t = VS_MISSING, b = VS_MISSING;
    if (r == VS_OK) {
        res = VS_OPEN_LOADED;
        s.disk_exists = 1;
        s.disk_hash = vmu_hash_of(buf);
        if (!vmu_image_ok(buf, VMU_SIZE)) say(0, "%s is not formatted (the game may offer to format it)", nm(VS_BIN));
    } else if (r == VS_MISSING) {
        t = io->read(VS_TMP, buf);
        if (t == VS_OK && vmu_image_ok(buf, VMU_SIZE)) {
            /* a power cut between removing the old file and renaming the new one */
            res = VS_OPEN_RECOVERED;
            if (!rw) say(0, "%s is missing: using the complete %s (read-only, left as it is)", nm(VS_BIN), nm(VS_TMP));
            else if (io->commit()) {
                s.disk_exists = 1;
                s.disk_hash = vmu_hash_of(buf);
                say(0, "%s was missing: recovered the complete %s", nm(VS_BIN), nm(VS_TMP));
            } else {
                say(1, "%s is missing and %s cannot be renamed: loaded it, but saving is OFF this session", nm(VS_BIN),
                    nm(VS_TMP));
                rw = 0;
                s.status = VS_ST_OFF;
            }
        } else if (t == VS_ERROR) res = VS_OPEN_UNUSABLE;
        /* A backup is only made from an existing file, so with one there the
         * file had saves and was lost (SD card damage, moved away). A blank
         * card would replace the backup at the next session's first save. */
        else if ((b = io->read(VS_BAK, NULL)) != VS_MISSING) res = VS_OPEN_UNUSABLE;
        else {
            res = VS_OPEN_NEW;
            if (t != VS_MISSING) say(0, "ignoring an incomplete %s", nm(VS_TMP));
        }
    } else res = VS_OPEN_UNUSABLE;

    if (res == VS_OPEN_UNUSABLE) {
        if (r == VS_BADSIZE) say(1, "%s is not a 128 KB memory card image", nm(VS_BIN));
        else if (r == VS_ERROR) say(1, "%s cannot be opened or read (it is not simply missing)", nm(VS_BIN));
        else if (t == VS_ERROR) say(1, "%s is missing and %s cannot be read", nm(VS_BIN), nm(VS_TMP));
        else if (b == VS_OK)
            say(1, "%s is missing but %s exists (the card as it was before the last session's first save): copy %s to %s"
                " to restore it, or delete %s to start a new card", nm(VS_BIN), nm(VS_BAK), nm(VS_BAK), nm(VS_BIN), nm(VS_BAK));
        else say(1, "%s is missing and %s cannot be checked", nm(VS_BIN), nm(VS_BAK));
        say(1, "memory card unplugged: NOTHING IS SAVED this session (the files are left as they are)");
        vmu_plug(0);
        s.status = VS_ST_OFF;
        free(buf);
        return res;
    }
    vmu_set_image(res == VS_OPEN_NEW ? NULL : buf);
    vmu_plug(1);
    free(buf);
    s.rw = rw;
    if (rw) s.bak_at_boot = io->read(VS_BAK, NULL);
    s.saved_writes = s.last_writes = vmu_writes();
    return res;
}

/* Before the first write of the session: VS_BIN (its current content cur)
 * to VS_BAK, read back. NULL when done or not wanted, else why the save must
 * stop. A VS_BAK left by this session's own failed attempt is never taken
 * for a backup: it is written again. */
static const char *backup(const u8 *cur) {
    int b = s.io->read(VS_BAK, NULL);
    if (b == VS_OK && !s.bak_tried && s.bak_at_boot != VS_OK) {
        say(0, "%s appeared during this session: left as it is", nm(VS_BAK));
        return NULL;
    }
    if (b != VS_OK && b != VS_MISSING) return "cannot check the backup file";
    if (b == VS_OK && !s.bak_tried && !vmu_image_ok(cur, VMU_SIZE)) {
        say(0, "%s kept: %s is not a formatted image", nm(VS_BAK), nm(VS_BIN));
        return NULL;
    }
    u8 *chk = (u8 *)malloc(VMU_SIZE);
    if (!chk) return "out of memory";
    u32 h = vmu_hash_of(cur);
    const char *err = NULL;
    s.bak_tried = 1;
    if (!s.io->write(VS_BAK, cur)) err = "cannot write the backup file";
    else if (s.io->read(VS_BAK, chk) != VS_OK || vmu_hash_of(chk) != h) err = "the backup file does not read back correctly";
    free(chk);
    if (!err) say(0, "copied %s to %s before the first save (hash %08lX)", nm(VS_BIN), nm(VS_BAK), (unsigned long)h);
    return err;
}

/* The image to VS_TMP, read back (buf: VMU_SIZE bytes of scratch). NULL on
 * success: VS_TMP then holds tmp_hash's image. */
static const char *write_tmp(u8 *buf) {
    u32 h = vmu_hash();
    s.tmp = TMP_FAILED; /* the write starts by removing or truncating the old one */
    if (!s.io->write(VS_TMP, vmu_image())) return "cannot write the temporary file";
    if (s.io->read(VS_TMP, buf) != VS_OK || vmu_hash_of(buf) != h) return "the temporary file does not read back correctly";
    s.tmp = TMP_DONE;
    s.tmp_hash = h;
    return NULL;
}

/* VS_BIN is missing although this session saw it or wrote VS_TMP. After a
 * replace that removed VS_BIN and then failed to rename (the 3DS replaces in
 * two steps), this session's complete VS_TMP is the only full copy of the
 * card: it is renamed first, never rewritten while VS_BIN is missing (*r
 * becomes VS_OK, cur holds it). A VS_TMP with no card in it (none, a short
 * file, this session's failed write) may be rewritten; one with a card this
 * session did not write is a conflict. NULL to go on with the save. */
static const char *bin_missing(u8 *cur, int *r, int *conflict) {
    int t = s.io->read(VS_TMP, cur);
    if (t == VS_OK && s.tmp == TMP_DONE && vmu_hash_of(cur) == s.tmp_hash) {
        if (!s.io->commit()) return "cannot rename the temporary file to the missing file";
        s.disk_exists = 1;
        s.disk_hash = s.tmp_hash;
        s.tmp = TMP_UNKNOWN;
        say(0, "%s was missing: renamed this session's complete %s to it first", nm(VS_BIN), nm(VS_TMP));
        *r = VS_OK;
        return NULL;
    }
    if (t == VS_ERROR) return "cannot read the temporary file";
    if (t == VS_OK && s.tmp != TMP_FAILED && vmu_image_ok(cur, VMU_SIZE)) {
        *conflict = 1;
        return "the file is missing and the temporary file holds a card this session did not write";
    }
    if (s.disk_exists) say(0, "%s has disappeared: writing it again", nm(VS_BIN));
    return NULL;
}

/* One save: check that the file is still what this session saw, back it up
 * (first write), temporary file, commit. NULL on success. */
static const char *save_once(int *conflict) {
    *conflict = 0;
    u8 *cur = (u8 *)malloc(VMU_SIZE);
    if (!cur) return "out of memory";
    const char *err = NULL;
    int r = s.io->read(VS_BIN, cur);
    if (r == VS_MISSING && (s.disk_exists || s.tmp == TMP_DONE)) err = bin_missing(cur, &r, conflict);
    if (!err && r == VS_ERROR) err = "cannot read the current file";
    if (!err && (r == VS_BADSIZE || (r == VS_OK && (!s.disk_exists || vmu_hash_of(cur) != s.disk_hash)))) {
        *conflict = 1;
        err = "the file was changed outside this session";
    }
    if (!err) {
        if (!s.backup_done && r == VS_OK) err = backup(cur);
        if (!err) s.backup_done = 1;
        if (!err) err = write_tmp(cur);
        if (!err && !s.io->commit()) err = "cannot replace the file with the temporary file";
        if (!err) {
            s.disk_exists = 1;
            s.disk_hash = s.tmp_hash;
            s.tmp = TMP_UNKNOWN; /* it is VS_BIN now */
        }
    }
    free(cur);
    return err;
}

/* final: the file is closed after this attempt (vmu_store_close_step), so a failure gets no further try */
static void attempt(u32 frame, const char *why, int final) {
    u32 w = vmu_writes();
    int conflict;
    const char *err = save_once(&conflict);
    if (!err) {
        s.saved_writes = w;
        s.fails = 0;
        s.gave_up = 0;
        s.status = VS_ST_OK;
        say(0, "frame %lu: saved %s (%s, %lu block writes, hash %08lX)", (unsigned long)frame, nm(VS_BIN), why,
            (unsigned long)w, (unsigned long)vmu_hash());
        return;
    }
    if (conflict) {
        s.rw = 0;
        s.status = VS_ST_OFF;
        say(1, "frame %lu: %s: %s. Saving is OFF, the file is left as it is: this session's progress is NOT saved",
            (unsigned long)frame, nm(VS_BIN), err);
        return;
    }
    s.fails++;
    if (final) { /* the badge keeps SAVE ERR for the session (VS_ST_RETRY): nothing retries it */
        s.status = VS_ST_RETRY;
        say(1, "frame %lu: saving %s FAILED (%s), attempt %lu: the file is closed now, %s keeps the previous complete save",
            (unsigned long)frame, nm(VS_BIN), err, (unsigned long)s.fails, nm(VS_BIN));
    } else if (s.close_wait) { /* the close step follows in this same frame and makes the one more attempt */
        s.status = VS_ST_RETRY;
        say(1, "frame %lu: saving %s FAILED (%s), attempt %lu: one more try now, then the file is closed", (unsigned long)frame,
            nm(VS_BIN), err, (unsigned long)s.fails);
    } else if (s.fails >= VS_MAX_TRIES) {
        s.gave_up = 1;
        s.status = VS_ST_OFF;
        say(1, "frame %lu: saving %s FAILED (%s), attempt %lu: no more tries until the game saves again", (unsigned long)frame,
            nm(VS_BIN), err, (unsigned long)s.fails);
    } else {
        s.next_try = frame + (VS_QUIET << (s.fails - 1));
        s.status = VS_ST_RETRY;
        say(1, "frame %lu: saving %s FAILED (%s), attempt %lu: next try at frame %lu", (unsigned long)frame, nm(VS_BIN), err,
            (unsigned long)s.fails, (unsigned long)s.next_try);
    }
}

static void track(u32 frame) {
    u32 w = vmu_writes();
    if (w == s.last_writes) return;
    s.last_writes = w;
    s.last_change = frame;
    s.cut_logged = 0;
    if (s.gave_up) { /* new data: a fresh round of tries */
        s.gave_up = 0;
        s.fails = 0;
        s.status = VS_ST_RETRY;
    }
}

int vmu_store_frame(u32 frame) {
    if (!s.rw) return 0;
    track(frame);
    if (s.last_writes == s.saved_writes || s.gave_up) return 0;
    /* The game's save has ended: its last write completed the FAT block (written
     * at once, so sleep or HOME right after the save loses nothing), or no block
     * write for VS_QUIET frames. */
    int finished = vmu_save_finished();
    if (!finished && frame - s.last_change < VS_QUIET) return 0;
    if (!finished && s.close_wait) return 0; /* closing: a save that ended by the quiet rule is not written (close_step) */
    if (s.fails && (s32)(frame - s.next_try) < 0) return 0;
    attempt(frame, finished ? "game save finished" : "game save over", 0);
    return 1;
}

/* closing (s.close_wait): the save under way at the close has ended without its FAT block (the quiet rule): it may be
 * cut short, so it is never written. 1 if that is the case now (logged once). */
static int quiet_ended_under_close(u32 frame) {
    if (!s.close_wait || s.last_writes == s.saved_writes || vmu_save_finished()) return 0;
    if (!s.quiet_logged) {
        s.quiet_logged = 1;
        say(1, "frame %lu: the game's save under way at the first warp ended without its last block (no block write for"
            " %u frames): it may be cut short, so it is NOT written, %s keeps the previous complete save",
            (unsigned long)frame, (unsigned)VS_QUIET, nm(VS_BIN));
    }
    return 1;
}

static int flush(u32 frame, int exiting, const char *why, int final) {
    if (!s.rw) return 0;
    track(frame);
    if (s.last_writes == s.saved_writes) return 0;
    if (frame - s.last_change < VS_QUIET && !vmu_save_finished()) {
        int lvl = exiting ? 2 : 1;
        if (s.cut_logged < lvl) {
            s.cut_logged = lvl;
            if (exiting)
                say(1, "frame %lu: exit while the game was still saving: that save was cut short and is NOT written,"
                    " %s keeps the previous complete save", (unsigned long)frame, nm(VS_BIN));
            else say(0, "frame %lu: the game is still saving: written once it has finished", (unsigned long)frame);
        }
        return 0;
    }
    if (quiet_ended_under_close(frame)) return 0;
    attempt(frame, why, final);
    return 1;
}

int vmu_store_flush(u32 frame, int exiting) { return flush(frame, exiting, exiting ? "exit" : "suspend", 0); }

int vmu_store_saving(u32 frame) {
    if (!s.rw) return 0;
    track(frame);
    return s.last_writes != s.saved_writes && !vmu_save_finished() && frame - s.last_change < VS_QUIET;
}

int vmu_store_close_step(u32 frame, u32 since, u32 max_wait) {
    if (!s.rw) return VS_CLOSE_NOW;
    if (vmu_store_saving(frame)) {
        s.close_wait = 1;
        if (frame - since < max_wait) return VS_CLOSE_WAIT;
        say(0, "frame %lu: the game's save was still under way %lu frames after the first warp asked to close the file: "
            "that save is NOT written, %s keeps the previous complete save", (unsigned long)frame, (unsigned long)max_wait,
            nm(VS_BIN));
        return VS_CLOSE_CAP;
    }
    if (quiet_ended_under_close(frame)) return VS_CLOSE_QUIET;
    /* the save has ended (by its FAT block, or before the close was asked): one attempt whatever the backoff says,
     * never a retry */
    return flush(frame, 0, "close", 1) ? VS_CLOSE_WROTE : VS_CLOSE_NOW;
}

int vmu_store_pending(u32 frame) {
    if (!s.rw) return 0;
    track(frame);
    return s.last_writes != s.saved_writes && !s.gave_up;
}

/* vmu_store_copy's file steps (the image cur, hash h): NULL on success; *kept = 1 when VS_COPY already held the file */
static const char *copy_steps(const u8 *cur, u32 h, u8 *chk, int *kept) {
    int c = s.io->read(VS_COPY, NULL);
    if (c != VS_OK && c != VS_MISSING) return "cannot check the previous copy";
    /* a copy that already holds this file stays: no new generation, so the older one is not pushed out */
    if (c == VS_OK && s.io->read(VS_COPY, chk) == VS_OK && vmu_hash_of(chk) == h) { *kept = 1; return NULL; }
    if (!s.io->write(VS_COPY_TMP, cur)) return "cannot write the copy";
    if (s.io->read(VS_COPY_TMP, chk) != VS_OK || vmu_hash_of(chk) != h) return "the copy does not read back correctly";
    /* the older generation goes only now, after the new one has been read back */
    if (c == VS_OK && !s.io->move(VS_COPY, VS_COPY_OLD)) return "cannot keep the previous copy";
    if (!s.io->move(VS_COPY_TMP, VS_COPY)) return "cannot rename the copy";
    if (s.io->read(VS_COPY, chk) != VS_OK || vmu_hash_of(chk) != h) return "the renamed copy does not read back correctly";
    return NULL;
}

int vmu_store_copy(u32 frame) {
    if (s.copied) return VS_COPY_DONE;
    if (!s.io || !s.rw || !s.io->move) return VS_COPY_NONE;
    if (!s.disk_exists && s.tmp != TMP_DONE) return VS_COPY_NONE; /* a new card, never saved: no file to keep */
    u8 *cur = (u8 *)malloc(VMU_SIZE), *chk = (u8 *)malloc(VMU_SIZE);
    const char *err = NULL;
    u32 h = 0;
    int kept = 0;
    if (!cur || !chk) err = "out of memory";
    else {
        int r = s.io->read(VS_BIN, cur);
        if (r == VS_MISSING) err = "the file is missing";
        else if (r != VS_OK) err = "cannot read the file";
        else if (!s.disk_exists || (h = vmu_hash_of(cur)) != s.disk_hash) err = "the file was changed outside this session";
        else err = copy_steps(cur, h, chk, &kept);
    }
    free(cur);
    free(chk);
    if (err) {
        say(0, "frame %lu: copying %s to %s before the first skip FAILED (%s): that skip is not taken", (unsigned long)frame,
            nm(VS_BIN), nm(VS_COPY), err);
        return VS_COPY_FAILED;
    }
    s.copied = 1;
    if (kept) {
        say(0, "frame %lu: %s already holds %s (hash %08lX): kept as the copy before the first skip of this session",
            (unsigned long)frame, nm(VS_COPY), nm(VS_BIN), (unsigned long)h);
        return VS_COPY_DONE;
    }
    say(0, "frame %lu: copied %s to %s before the first skip of this session (hash %08lX; the copy before it is %s)",
        (unsigned long)frame, nm(VS_BIN), nm(VS_COPY), (unsigned long)h, nm(VS_COPY_OLD));
    return VS_COPY_DONE;
}

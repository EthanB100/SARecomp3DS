#pragma once
/* Boot identity and the mod-compatibility layer (docs/MODS.md), called from
 * dc_boot. The app runs Sonic Adventure PAL v1.003 from the PC installer's
 * RAM snapshot (postpal-main-ram.bin) and the disc's data and overlay files:
 *
 *   gameid_snapshot  right after the snapshot is loaded: the FNV-1a of its
 *                    program text (0x8C010000-0x8C1BE000, the disc's
 *                    1ST_READ.BIN as loaded) against PAL v1.003's; the whole
 *                    16 MiB are hashed too, logged only (installs may differ
 *                    in data).
 *   gameid_disc      after gd_open: IP.BIN (product MK-5100050, version
 *                    V1.003; another area or hardware id is a warning), the
 *                    SONICAD resync, the 1ST_READ.BIN check, whether the
 *                    copy of the disc is whole, the game: line.
 *                    Its disc reads stay out of the disc counters (gd_quiet).
 *
 * Check modes (gameid_set_check before dc_boot):
 *   0  log only, never refuse;
 *   1  refuse a wrong snapshot or disc and a copy of the disc that is not
 *      complete; 1ST_READ.BIN's directory record is compared (the 3DS default);
 *   2  as 1, plus 1ST_READ.BIN's content whenever its size is PAL v1.003's,
 *      wherever it lies (6.7 MB read at boot; the host default). The host
 *      reads SA_DISC_CHECK=0|1|2, the 3DS config.txt's disc_check=0|1|2.
 * gameid_set_hint (before dc_boot) names that key in the messages: the
 * snapshot's refusal says how to skip the check (key=0), the disc's names
 * docs/MODS.md only. Default: SA_DISC_CHECK.
 * A refusal is the last line dc_boot logs (the 3DS shows it under "Boot
 * failed"): the snapshot's at once, the disc's after the game: line.
 *
 * SONICAD resync: the snapshot holds the game's frozen copy of the /SONICAD
 * directory (the game never reads it again): a header at 0x8C6959A0
 * {count with '.' and '..', capacity, the directory's FAD, 0} and capacity
 * slots of 44 bytes from 0x8C6959B0 {u32 lba, u32 size, u8 ISO flags, u8,
 * char name[34]}: '.', '..', then the files (2,067 on PAL v1.003, from
 * 0x8C695A08 to 0x8C6ABD4C). Each slot whose file has another LBA or size on
 * the disc gets the disc's values (plain data written before frame 0), as
 * does the ADX partition of EVENT_ADX_US.AFS at 0x8C7A52E4 (its start and
 * per-file sector table, loaded before the snapshot). Logged as
 *   disc: SONICAD N files: stock
 *   disc: SONICAD N files: M changed (first NAME lba a->b size c->d), K missing on disc (kept),
 *         J on disc not in the game's table (ignored)
 *   disc: SONICAD directory moved (lba a->b size c->d, root lba e->f): ...   when it did
 *   disc: SONICAD EVENT_ADX_US.AFS partition ...                             when it changed
 * (separate lines: the 3DS log keeps 255 characters of a line).
 * New files have no slot; files the snapshot already holds in RAM are not
 * reloaded.
 *
 * The game: line (one line, boot.txt, session logs, host stdout):
 *   game: snapshot %08X ok|OTHER file %08X disc "%10s" "%6s" area "%8s" ok|OTHER
 *         dir %08X stock|resynced:%u|skipped 1st stock|moved|record-differs|content-differs|unchecked
 *         check %d
 * snapshot = FNV of the program text, file = FNV of the whole snapshot,
 * disc = IP.BIN's product and version (unprintable bytes and '"' as '?'),
 * then ok when IP.BIN's hardware id and area are PAL v1.003's too, dir = FNV
 * of the SONICAD directory's sectors (0 if not found): stock = PAL v1.003's
 * directory and no slot rewritten, resynced:M = M slots rewritten, skipped =
 * no table in the snapshot or no /SONICAD on the disc; 1st = 1ST_READ.BIN's
 * verdict: stock (mode 2: the content hashed; modes 0-1: the record, LBA and
 * size, is PAL v1.003's), moved (mode 2: stock content at another LBA),
 * content-differs (mode 2: another size, or the content hashed differently),
 * record-differs (modes 0-1: another LBA or size, content not read),
 * unchecked (not found, or no memory to hash it); check = the mode. Replays
 * compare it (replog.h). */
#include "core/types.h"

void gameid_set_check(int mode);
/* key: the check mode's name in messages ("disc_check"). */
void gameid_set_hint(const char *key);
int  gameid_check_mode(void);
/* dc_boot: 1 = go on, 0 = refused (logged). */
int  gameid_snapshot(const u32 *file_fnv);  /* file_fnv: the whole image's FNV where it is known (snapcopy.h), else NULL */
u32  gameid_file_fnv(void);                 /* the whole image's FNV, after gameid_snapshot */
int  gameid_known_image(u32 fnv);           /* the whole-image FNV of the prepared image or of the PC installer's snapshot? */
int  gameid_disc(void);
/* After gameid_disc: 1 when the copy of the disc is not complete, which refuses the start but with check 0. */
int  gameid_copy_cut(void);
/* After a preparation that the disc's boot file ended (coldboot.h COLD_FAILED; the disc is opened again): what is wrong with the
 * copy. DAMAGED: the European disc and nothing missing, so its boot file is another one (a damaged copy or a modified disc);
 * UNKNOWN: another release, or a disc that cannot be opened. */
enum { GAMEID_COPY_UNKNOWN, GAMEID_COPY_CUT, GAMEID_COPY_DAMAGED };
int  gameid_copy(const char *gdi_path);
/* The game: line of this boot without "game: " and the newline ("" before gameid_disc). */
const char *gameid_line(void);

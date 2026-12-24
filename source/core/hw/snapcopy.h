#pragma once
/* The packed copy of the start-up image (postpal-main-ram.bin). A third of the image's 16 MiB is empty and the rest packs well, so
 * a file of about 4.3 MB read in a few large requests replaces most of what a start spends on the SD card. The app makes the
 * copy itself, once, in a start that had to read the .bin; the .bin stays and stays the truth:
 *
 *   - only the two known images get a copy (gameid.h gameid_known_image: the hash of all 16 MB). So one wrong read of the .bin in
 *     the start that makes the copy cannot stay for good, and a changed .bin (a mod's) is read itself at every start;
 *   - the copy names the .bin it was made from by its size and its time stamp; when either differs, the .bin is read and, if it is a
 *     known image, a new copy made. A .bin whose time cannot be read never gets one;
 *   - a copy that is cut short, damaged or of another version is not used (the header and the packed bytes have a hash each, and
 *     every block must unpack to exactly its size from exactly its bytes); it is deleted;
 *   - it is written under another name, read back, unpacked, compared with the memory it was made from, and only then renamed.
 *     No room, a write that fails or no memory: no copy, and nothing is said but a log line.
 *
 * Format, little-endian words: magic "SAPC", version, image size, the .bin's time (2 words), the image's FNV-1a over its words,
 * number of blocks, each block's packed size, the FNV-1a of all packed bytes, the FNV-1a of the header so far; then the blocks,
 * one for each MiB of the image, in the LZ4 block format (written from its public description; no code of LZ4's is used), or as
 * they are when that is not shorter. */
#include "core/types.h"

/* The copy's path; NULL (default): none is read and none made. Set before dc_boot. */
extern const char *g_snapcopy_path;
/* A file's size and time stamp; 0 when either cannot be told. NULL: stat() (the PC). */
extern int (*g_snapcopy_stat)(const char *path, u64 *size, u64 *time);
/* Free bytes where the copy goes, NULL or ~0: not known (it is tried). */
extern u64 (*g_snapcopy_room)(void);

/* Unpacks copy into ram (size bytes: the image) when it belongs to the .bin at bin; *fnv: the image's FNV. 1: done. 0: there is no
 * copy to use, and one that was there is deleted; ram may hold anything then. -1: the same, but the copy stays: only memory was
 * short. */
int snapcopy_load(const char *copy, const char *bin, u8 *ram, u32 size, u32 *fnv);
/* Makes copy from ram, which holds what the .bin at bin holds. 1: made. */
int snapcopy_make(const char *copy, const char *bin, const u8 *ram, u32 size, u32 fnv);

#pragma once
/* PRS decompression: SEGA's LZ77 variant of Sonic Adventure's .PRS files
 * (the same format as tools/disc/prs.py, which documents the stream). */
#include "core/types.h"

/* Decompress src (n bytes) into dst (at most cap bytes). Returns the output
 * size, 0 on a stream that runs past its input or would overflow dst. */
u32 prs_decompress(const u8 *src, u32 n, u8 *dst, u32 cap);

# pl_mpeg (third-party)

`pl_mpeg.h`: PL_MPEG, an MPEG-1 video decoder, MP2 audio decoder and MPEG-PS demuxer in one C header,
by Dominic Szablewski (https://phoboslab.org). Used by the fast engine's native movie decoding (both 3DS apps) (engine
ABI 3): only its video decoder, plus its demuxer in the console movie bench
(`mn_demux_video`, config `movie_bench=1`). The audio decoder (which the header says is based on kjmp2 by Martin J.
Fiedler) is not used.

- **What uses it:** `source/core/natives/movie_native.c` includes `source/core/natives/pl_mpeg_sa.h`, a version of this
  header adapted to the game's decoder rounding and made faster. It is generated from the unmodified `pl_mpeg.h` here by
  `python -I tools/packaging/pl_mpeg_sa_gen.py third_party/pl_mpeg/pl_mpeg.h source/core/natives/pl_mpeg_sa.h` (do not
  edit it by hand). The generated header is in git (it is derived from this MIT-licensed file, not from the game).
  pl_mpeg's code in it stays under the MIT notice below; the replacements are this project's (GPL-2.0-or-later), so the
  header as a whole is GPL-2.0-or-later.
- **Where it is documented:** docs/design/fast-runtime.md ("Movies: native decoding"), docs/CONFIG.md (config keys
  `movie_decode`, `movie_core`).
- **Only the fast engine decodes movies this way.** The exact engine (PC checks only) keeps the game's own decoder (the log says
  `movie: the game's decoder (fast mode off)`).
- `pl_mpeg.h` here is unmodified since it was added on 2026-10-28.

- Source: https://github.com/phoboslab/pl_mpeg
- File: https://raw.githubusercontent.com/phoboslab/pl_mpeg/c871f2be022ece7ef4f64230b4fb8e1fb9eb6023/pl_mpeg.h
- Commit: `c871f2be022ece7ef4f64230b4fb8e1fb9eb6023` (the repository's master on the download date)
- Downloaded: 2026-10-28, unmodified; 141,424 bytes, 4,439 lines,
  SHA-256 `3a8cb30c83c2a1147719c30fe0c8b93da2987aa43140077c575b39aaa75fc2c9`
- Checked before adding: plain ASCII C, includes only `<stdint.h>`, `<string.h>`, `<stdlib.h>`, `<stdio.h>`;
  no system, process, network or inline-assembly calls; file access only through its optional
  `plm_buffer_create_with_filename` (not used here).

## License

The header carries `SPDX-License-Identifier: MIT` and the author's name, and the upstream README calls the library MIT
licensed; the upstream repository has no separate licence file (looked at on 2026-11-09). The text below is the MIT
licence the SPDX identifier names, with the author's name:

```
The MIT License (MIT)

Copyright (c) 2019 Dominic Szablewski

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

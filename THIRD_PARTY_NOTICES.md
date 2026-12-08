# Third-party notices

This project's own code (Copyright (C) 2026 EthanB100 and contributors) is released under the GNU General Public
License, version 2 or (at your option) any later version (`SPDX-License-Identifier: GPL-2.0-or-later`; the text is in
`LICENSE`). The items below are other people's work, included in the repository or used to build and test it. Their
notices stay with them; the combined work is under the GPL.

## Included in the repository

### pl_mpeg (MIT)

- Where: `third_party/pl_mpeg/pl_mpeg.h` (unmodified, commit `c871f2be022ece7ef4f64230b4fb8e1fb9eb6023`, with its
  `README.md`), and `source/core/natives/pl_mpeg_sa.h`, generated from it by `tools/packaging/pl_mpeg_sa_gen.py` (a
  derived work; the generated header keeps the original header comment).
- Upstream: https://github.com/phoboslab/pl_mpeg, by Dominic Szablewski.
- The header carries `SPDX-License-Identifier: MIT` and the author's name; the upstream repository has no separate
  licence file, so the text below is the MIT licence the identifier names. Its audio part is based on kjmp2 by Martin
  J. Fiedler; this project does not use it.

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

### bannertool CGFX template (MIT)

- Where: `tools/packaging/mkbanner.py` (the `CGFX_TEMPLATE`, copied from bannertool's `source/3ds/data.h`; the banner
  writer follows bannertool's "makebanner" path), imported by `tools/packaging/mkicon.py`. The same notice is in
  `mkbanner.py`'s docstring.
- Upstream: bannertool by Steveice10, maintained by carstene1ns (https://github.com/carstene1ns/3ds-bannertool).

```
Copyright (C) 2015-2017 Steveice10
Copyright (C) 2024-2026 carstene1ns

Permission is hereby granted, free of charge, to any person obtaining a copy of this software
and associated documentation files (the "Software"), to deal in the Software without
restriction, including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or
substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

### libctru's console font (zlib)

- Where: `source/platform/host/hud_split.c`, the table `k_font[95][8]`: libctru's default 8x8 console font, used by a
  PC check to model the 3DS bottom screen.
- Upstream: https://github.com/devkitPro/libctru. Licence as given in its README:

```
This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any
damages arising from the use of this software.

Permission is granted to anyone to use this software for any
purpose, including commercial applications, and to alter it and
redistribute it freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you
   must not claim that you wrote the original software. If you use
   this software in a product, an acknowledgment in the product
   documentation would be appreciated but is not required.
2. Altered source versions must be plainly marked as such, and
   must not be misrepresented as being the original software.
3. This notice may not be removed or altered from any source
   distribution.
```

## Used to build and test, not included

Their licences apply to the binaries built with them, the release CIA included (a `.3dsx` or CIA links libctru,
citro3d and the newlib/libgcc runtime).

| Software | Used for | Licence |
|---|---|---|
| devkitPro / devkitARM | the 3DS cross compiler and tools (https://devkitpro.org) | GCC and binutils: GPL-3.0-or-later; the runtime GCC links into a program (libgcc) carries the GCC Runtime Library Exception, version 3.1. newlib: the permissive licences of its authors (mostly BSD-style, some MIT), collected in its `COPYING.NEWLIB` (https://github.com/devkitPro/newlib); its two LGPL entries apply only to Linux targets. devkitPro's tools ship their own `COPYING` files (`3dstools`, `picasso`, `tex3ds`, ... are GPL) |
| libctru (devkitPro) | the 3DS system library | zlib (text above, from its README) |
| citro3d (fincs, https://github.com/fincs/citro3d) | the 3DS GPU library | zlib: "Copyright (C) 2014-2018 fincs", the same three conditions as the text above (its `LICENSE` file) |
| makerom (3DSGuy / Project_CTR, https://github.com/3DSGuy/Project_CTR) | building CIAs (`tools/packaging/build_cia.sh`) | MIT: "Copyright (c) 2014 3DSGuy, (c) 2014 applestash, (c) 2015-2022 Jakcron" (its `makerom/LICENSE`) |
| Azahar (https://github.com/azahar-emu/azahar) | the 3DS emulator the `tools/azahar/*` scripts drive | GPL-3.0-or-later (its `LICENSE.txt` and file headers) |
| LLVM clang | the host runner build (`tools/run_host.sh`) | Apache-2.0 with LLVM Exceptions (its `LICENSE.TXT`) |
| Luma3DS, FBI | running homebrew and installing CIAs on a console | not used by any script; their own licences apply |

## Credits and facts taken from other projects

- The CPU state right after the PAL 50/60 Hz screen (`boot_apply_postpal_state` in `source/core/hw/hle.c`) was first
  taken from the RAM snapshot the installer of the PC project Sonic Adventure Recompiled by SoNiCFReaK writes
  (https://github.com/sonicfreak1337/SARecomp; it has no licence file). The app and the PC runner now make the snapshot
  from the disc themselves (`source/core/hw/coldboot.c`); it was checked against that installer's, and the
  maintainer's test references were made on it. No code was copied from it.
- Comments in `source/core/sound/aica.c`, `source/core/hw/dc_hw.c`, `source/platform/3ds/pvr_c3d.c` and
  `source/core/video/pvr_tex.c` name Flycast, MAME, Highly Theoretical and KallistiOS as the source of *hardware
  behaviour* (ADPCM saturation, attenuation, interpolation, timing, mip offsets). The code re-implements behaviour and
  facts; the one place that follows another project's presentation closely is attributed where it is:
  - `source/core/video/pvr_tex.c`, `k_mip_other` / `k_mip_vq`: the PowerVR2's mip offsets (a geometric series);
    Flycast's `OtherMipPoint` / `VQMipPoint` (`TexCache.cpp`, GPL-2.0-or-later) hold the same eleven values.
  - The ADPCM decoder in `aica.c` is the published Yamaha algorithm, written for this project; the one detail beyond it
    (the difference saturates at 0x7FFF) is credited in the comment to MAME's `DecodeADPCM` (BSD-3-Clause, ElSemi,
    Deunan Knute, R. Belmont) and Flycast.
  - The field timing in `dc_hw.c` uses the same model as Flycast's `CalculateSync` (the register semantics and the
    interlace halving); no code was taken. KallistiOS (BSD-3-Clause) is named only for enum names in a comment in
    `pvr_c3d.c`; Highly Theoretical (GPL-3.0) only for behaviour (the 14-bit interpolation fraction, the 1 x clip).
- The sound CPU's address decode in `source/core/sound/arm7.c` (24 address bits; below 0x800000 the 2 MB of sound RAM,
  repeated, above it the AICA's 32 KB of registers, repeated) is the decode Flycast documents in its
  `aica::arm::readMem` / `writeMem` (GPL-2.0-or-later): a hardware fact, credited in the comment. The code is this
  project's own.

"Sonic Adventure", "Dreamcast" and the names of the game's levels and characters belong to SEGA. CRI Middleware's Sofdec
and ADX are the game's middleware: this project contains none of their code (the apps decode the game's movies with
pl_mpeg). This project is unofficial and is not affiliated with or endorsed by SEGA, Sonic Team, CRI Middleware or
Nintendo. Dreamcast is a trademark of SEGA. Nintendo 3DS is a trademark of Nintendo. Other names are the marks of their
owners (PowerVR: Imagination Technologies; the AICA and the SH-4 are Yamaha's and Hitachi's, now Renesas's, designs).

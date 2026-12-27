# Third-party notices

This project's own code (Copyright (C) 2026 EthanB100 and contributors) is released under the GNU General Public
License, version 2 or (at your option) any later version (`SPDX-License-Identifier: GPL-2.0-or-later`; the text is in
`LICENSE`). The items below are other people's work, included in the repository or used to build and test it. Their
notices stay with them. The repository's code as a whole is under the GPL; the release CIA also holds Mbed TLS under
the Apache License 2.0, which combines with version 3 of the GPL (which "any later version" allows).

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

### Monocypher (CC0-1.0 or BSD-2-Clause)

- Where: `source/platform/3ds/third_party/monocypher/` (`monocypher.c`, `monocypher.h`, and from the release's
  `src/optional/` folder `monocypher-ed25519.c` and `monocypher-ed25519.h`, all four unmodified, beside the release's
  `LICENCE.md`), compiled through `source/platform/3ds/update_mono.c` and `update_sig.c` into the play app's update
  check (its Ed25519 check, `crypto_ed25519_check`) and into the PC checks and tools that run the same check.
- Upstream: Monocypher 4.0.3 by Loup Vaillant, Michael Savage and Fabio Scotoni, https://monocypher.org, the release
  archive `monocypher-4.0.3.tar.gz` of https://github.com/LoupVaillant/Monocypher/releases/tag/4.0.3 (sha256
  `8cc9bc341a66249016db9bd70e9142d8d0aef9945973744b1ac05dbc55d8ee66`, equal to the digest GitHub lists for it).
- Dual-licensed: the user may take it under CC0-1.0 or under the 2-clause BSD licence. This project takes it under
  the BSD licence, whose text follows; the whole `LICENCE.md`, with the CC0 text, is beside the files.

```
Copyright (c) 2017-2023, Loup Vaillant
Copyright (c) 2017-2019, Michael Savage
Copyright (c) 2017-2023, Fabio Scotoni
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

1. Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright
   notice, this list of conditions and the following disclaimer in the
   documentation and/or other materials provided with the
   distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
(INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## Included in the release CIA, not in the repository

The app links three of devkitPro's 3DS libraries for the update check and Update now
(`source/platform/3ds/update.c`); the hardware test links none of them. They are installed with devkitPro's package
manager ([docs/BUILDING.md](docs/BUILDING.md)); the texts below are the licence files those packages install under
`portlibs/3ds/licenses/`.

### curl 8.4.0 (curl licence)

- Package `3ds-curl` 8.4.0-1 (devkitPro's build of libcurl, with its 3DS patches). Upstream: https://curl.se.
- Licence file `3ds-curl/COPYING`:

```
COPYRIGHT AND PERMISSION NOTICE

Copyright (c) 1996 - 2023, Daniel Stenberg, <daniel@haxx.se>, and many
contributors, see the THANKS file.

All rights reserved.

Permission to use, copy, modify, and distribute this software for any purpose
with or without fee is hereby granted, provided that the above copyright
notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF THIRD PARTY RIGHTS. IN
NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE
OR OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of a copyright holder shall not
be used in advertising or otherwise to promote the sale, use or other dealings
in this Software without prior written authorization of the copyright holder.
```

### Mbed TLS 2.28.8 (Apache-2.0 or GPL-2.0-or-later; taken under Apache-2.0)

- Package `3ds-mbedtls` 2.28.8-1 (devkitPro's build, which takes its random numbers from the 3DS's `ssl:C` service).
  Upstream: https://github.com/Mbed-TLS/mbedtls, "Copyright The Mbed TLS Contributors".
- Licence file `3ds-mbedtls/LICENSE` begins:

```
Mbed TLS files are provided under a dual [Apache-2.0](https://spdx.org/licenses/Apache-2.0.html)
OR [GPL-2.0-or-later](https://spdx.org/licenses/GPL-2.0-or-later.html) license.
This means that users may choose which of these licenses they take the code
under.
```

- This project takes it under the Apache License 2.0 and does not change it; the package installs no NOTICE file.
  The licence, as the file gives it:

```
                                 Apache License
                           Version 2.0, January 2004
                        http://www.apache.org/licenses/

   TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION

   1. Definitions.

      "License" shall mean the terms and conditions for use, reproduction,
      and distribution as defined by Sections 1 through 9 of this document.

      "Licensor" shall mean the copyright owner or entity authorized by
      the copyright owner that is granting the License.

      "Legal Entity" shall mean the union of the acting entity and all
      other entities that control, are controlled by, or are under common
      control with that entity. For the purposes of this definition,
      "control" means (i) the power, direct or indirect, to cause the
      direction or management of such entity, whether by contract or
      otherwise, or (ii) ownership of fifty percent (50%) or more of the
      outstanding shares, or (iii) beneficial ownership of such entity.

      "You" (or "Your") shall mean an individual or Legal Entity
      exercising permissions granted by this License.

      "Source" form shall mean the preferred form for making modifications,
      including but not limited to software source code, documentation
      source, and configuration files.

      "Object" form shall mean any form resulting from mechanical
      transformation or translation of a Source form, including but
      not limited to compiled object code, generated documentation,
      and conversions to other media types.

      "Work" shall mean the work of authorship, whether in Source or
      Object form, made available under the License, as indicated by a
      copyright notice that is included in or attached to the work
      (an example is provided in the Appendix below).

      "Derivative Works" shall mean any work, whether in Source or Object
      form, that is based on (or derived from) the Work and for which the
      editorial revisions, annotations, elaborations, or other modifications
      represent, as a whole, an original work of authorship. For the purposes
      of this License, Derivative Works shall not include works that remain
      separable from, or merely link (or bind by name) to the interfaces of,
      the Work and Derivative Works thereof.

      "Contribution" shall mean any work of authorship, including
      the original version of the Work and any modifications or additions
      to that Work or Derivative Works thereof, that is intentionally
      submitted to Licensor for inclusion in the Work by the copyright owner
      or by an individual or Legal Entity authorized to submit on behalf of
      the copyright owner. For the purposes of this definition, "submitted"
      means any form of electronic, verbal, or written communication sent
      to the Licensor or its representatives, including but not limited to
      communication on electronic mailing lists, source code control systems,
      and issue tracking systems that are managed by, or on behalf of, the
      Licensor for the purpose of discussing and improving the Work, but
      excluding communication that is conspicuously marked or otherwise
      designated in writing by the copyright owner as "Not a Contribution."

      "Contributor" shall mean Licensor and any individual or Legal Entity
      on behalf of whom a Contribution has been received by Licensor and
      subsequently incorporated within the Work.

   2. Grant of Copyright License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      copyright license to reproduce, prepare Derivative Works of,
      publicly display, publicly perform, sublicense, and distribute the
      Work and such Derivative Works in Source or Object form.

   3. Grant of Patent License. Subject to the terms and conditions of
      this License, each Contributor hereby grants to You a perpetual,
      worldwide, non-exclusive, no-charge, royalty-free, irrevocable
      (except as stated in this section) patent license to make, have made,
      use, offer to sell, sell, import, and otherwise transfer the Work,
      where such license applies only to those patent claims licensable
      by such Contributor that are necessarily infringed by their
      Contribution(s) alone or by combination of their Contribution(s)
      with the Work to which such Contribution(s) was submitted. If You
      institute patent litigation against any entity (including a
      cross-claim or counterclaim in a lawsuit) alleging that the Work
      or a Contribution incorporated within the Work constitutes direct
      or contributory patent infringement, then any patent licenses
      granted to You under this License for that Work shall terminate
      as of the date such litigation is filed.

   4. Redistribution. You may reproduce and distribute copies of the
      Work or Derivative Works thereof in any medium, with or without
      modifications, and in Source or Object form, provided that You
      meet the following conditions:

      (a) You must give any other recipients of the Work or
          Derivative Works a copy of this License; and

      (b) You must cause any modified files to carry prominent notices
          stating that You changed the files; and

      (c) You must retain, in the Source form of any Derivative Works
          that You distribute, all copyright, patent, trademark, and
          attribution notices from the Source form of the Work,
          excluding those notices that do not pertain to any part of
          the Derivative Works; and

      (d) If the Work includes a "NOTICE" text file as part of its
          distribution, then any Derivative Works that You distribute must
          include a readable copy of the attribution notices contained
          within such NOTICE file, excluding those notices that do not
          pertain to any part of the Derivative Works, in at least one
          of the following places: within a NOTICE text file distributed
          as part of the Derivative Works; within the Source form or
          documentation, if provided along with the Derivative Works; or,
          within a display generated by the Derivative Works, if and
          wherever such third-party notices normally appear. The contents
          of the NOTICE file are for informational purposes only and
          do not modify the License. You may add Your own attribution
          notices within Derivative Works that You distribute, alongside
          or as an addendum to the NOTICE text from the Work, provided
          that such additional attribution notices cannot be construed
          as modifying the License.

      You may add Your own copyright statement to Your modifications and
      may provide additional or different license terms and conditions
      for use, reproduction, or distribution of Your modifications, or
      for any such Derivative Works as a whole, provided Your use,
      reproduction, and distribution of the Work otherwise complies with
      the conditions stated in this License.

   5. Submission of Contributions. Unless You explicitly state otherwise,
      any Contribution intentionally submitted for inclusion in the Work
      by You to the Licensor shall be under the terms and conditions of
      this License, without any additional terms or conditions.
      Notwithstanding the above, nothing herein shall supersede or modify
      the terms of any separate license agreement you may have executed
      with Licensor regarding such Contributions.

   6. Trademarks. This License does not grant permission to use the trade
      names, trademarks, service marks, or product names of the Licensor,
      except as required for reasonable and customary use in describing the
      origin of the Work and reproducing the content of the NOTICE file.

   7. Disclaimer of Warranty. Unless required by applicable law or
      agreed to in writing, Licensor provides the Work (and each
      Contributor provides its Contributions) on an "AS IS" BASIS,
      WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or
      implied, including, without limitation, any warranties or conditions
      of TITLE, NON-INFRINGEMENT, MERCHANTABILITY, or FITNESS FOR A
      PARTICULAR PURPOSE. You are solely responsible for determining the
      appropriateness of using or redistributing the Work and assume any
      risks associated with Your exercise of permissions under this License.

   8. Limitation of Liability. In no event and under no legal theory,
      whether in tort (including negligence), contract, or otherwise,
      unless required by applicable law (such as deliberate and grossly
      negligent acts) or agreed to in writing, shall any Contributor be
      liable to You for damages, including any direct, indirect, special,
      incidental, or consequential damages of any character arising as a
      result of this License or out of the use or inability to use the
      Work (including but not limited to damages for loss of goodwill,
      work stoppage, computer failure or malfunction, or any and all
      other commercial damages or losses), even if such Contributor
      has been advised of the possibility of such damages.

   9. Accepting Warranty or Additional Liability. While redistributing
      the Work or Derivative Works thereof, You may choose to offer,
      and charge a fee for, acceptance of support, warranty, indemnity,
      or other liability obligations and/or rights consistent with this
      License. However, in accepting such obligations, You may act only
      on Your own behalf and on Your sole responsibility, not on behalf
      of any other Contributor, and only if You agree to indemnify,
      defend, and hold each Contributor harmless for any liability
      incurred by, or claims asserted against, such Contributor by reason
      of your accepting any such warranty or additional liability.

   END OF TERMS AND CONDITIONS
```

### zlib 1.3.1 (zlib licence)

- Package `3ds-zlib` 1.3.1-1, Copyright (C) 1995-2024 Jean-loup Gailly and Mark Adler. Upstream: https://zlib.net. curl links it; the
  update check never asks for compressed answers.
- Licence file `3ds-zlib/LICENSE`, its licence part (the file goes on with a note from the authors):

```
  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.

  Jean-loup Gailly        Mark Adler
  jloup@gzip.org          madler@alumni.caltech.edu
```

## Used to build and test, not included

Their licences apply to the binaries built with them, the release CIA included (a `.3dsx` or CIA links libctru,
citro3d and the newlib/libgcc runtime; the app also links the three libraries of the section above).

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
  (https://github.com/sonicfreak1337/SARecomp, which no longer opens on 2026-12-26; it had no licence file). The app and
  the PC runner now make the snapshot from the disc themselves (`source/core/hw/coldboot.c`); it was checked against that
  installer's, and the maintainer's test references were made on it. No code was copied from it.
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

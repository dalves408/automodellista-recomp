# Third-party notices

Auto Modellista Recomp is licensed under the GNU General Public License v3 (`LICENSE`). It includes or is built on the works below, used under their own licenses, which are compatible with the GPL v3 and whose notices are kept here.

*Auto Modellista* itself (its code, recompiled from your own disc, and its data) is Capcom's and is not covered by any of these licenses; none of it is in this repository.

## xboxrecomp

The static recompilation toolkit (`external/xboxrecomp`, https://github.com/sp00nznet/xboxrecomp), and the new-game templates `src/main.c`, `src/recomp_manual.c` and `CMakeLists.txt` started from. This project's changes to it are the files in `patches/`.

```
MIT License

Copyright (c) 2026 sp00nz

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

## apexJCL/automodellista-recomp

The widescreen (Hor+) work was ported from https://github.com/apexJCL/automodellista-recomp.

```
MIT License

Copyright (c) 2026 apexJCL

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

## SDL3

Controllers (`external/SDL3`, `SDL3.dll`, https://libsdl.org); shipped beside the game as `SDL3-LICENSE.txt`.

```
Copyright (C) 1997-2026 Sam Lantinga <slouken@libsdl.org>
  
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
```

## SMAA

Anti-aliasing shader and lookup textures (`external/smaa`, https://github.com/iryoku/smaa).

```
Copyright (C) 2013 Jorge Jimenez (jorge@iryoku.com)
Copyright (C) 2013 Jose I. Echevarria (joseignacioechevarria@gmail.com)
Copyright (C) 2013 Belen Masia (bmasia@unizar.es)
Copyright (C) 2013 Fernando Navarro (fernandn@microsoft.com)
Copyright (C) 2013 Diego Gutierrez (diegog@unizar.es)

Permission is hereby granted, free of charge, to any person obtaining a copy
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software. As clarification, there is no
requirement that the copyright notice and permission be included in binary
distributions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## stb_image

Reads the borders' pictures (`src/am_border.c`) and, on Linux and Android, texture packs: `external/stb/stb_image.h` (nothings/stb). Public domain (Unlicense) or MIT, at your choice; the full text is at the end of the file.

## dr_wav, dr_mp3 and stb_vorbis

The audio decoders behind custom music (`src/am_music.c`): `external/dr_libs/dr_wav.h` (mackron/dr_libs tag wav-0.14.6), `external/dr_libs/dr_mp3.h` (mackron/dr_libs tag mp3-0.7.4) and `external/stb/stb_vorbis.c` (nothings/stb v1.25). Each is public domain (Unlicense) or MIT No Attribution, at your choice; the full text is at the end of each file.

## LZMA SDK

The 7z decoder `am_texture_download.exe` unpacks the hi-res texture pack with (the settings' textures page;
`tools/installer/texture_unpack.c`): `external/lzma`, from the LZMA SDK 25.01 by Igor Pavlov (https://www.7-zip.org/sdk.html).
It is in the public domain: "LZMA SDK is written and placed in the public domain by Igor Pavlov." (`external/lzma/lzma-sdk.txt`)

## SPIRV-Tools (Android builds)

The shader optimizer for older graphics drivers (`src/vk/am_vk_opt.cpp`), built from the Android NDK's own copy
(`sources/third_party/shaderc/third_party/spirv-tools`; https://github.com/KhronosGroup/SPIRV-Tools): Copyright
The Khronos Group Inc. and contributors, under the Apache License 2.0 (https://www.apache.org/licenses/LICENSE-2.0).

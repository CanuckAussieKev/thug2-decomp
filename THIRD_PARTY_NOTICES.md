# Third-party code

This project contains or downloads the following. Their licences apply to those parts; binaries built
from this repo include them, so keep these notices with any distributed `thug2-decomp.exe`.

| Component | Where | Licence |
|---|---|---|
| quickjs-ng v0.17.0 - https://github.com/quickjs-ng/quickjs | downloaded with SHA-256 verification by CMakeLists.txt (the game: the TypeScript scripts, src/script_qb/ts_bridge.cpp) and by the standalone scripting/CMakeLists.txt; core statically linked, no quickjs-libc OS modules | MIT - below |
| PartyMod v1.0.4 (PARTYMANX) - https://github.com/PARTYMANX/partymod-thug2 | moved into the game's source (`src/game/`; each file with its code says so; code doing what PartyMod did is marked "Originally from PartyMod Fixes") - PartyMod's window, input, widescreen, settings and fixes | MIT - below |
| SDL3 3.2.30 (Sam Lantinga and contributors) - https://github.com/libsdl-org/SDL, release-3.2.30 | downloaded at configure time (FetchContent, SHA-256 checked: the official Visual C++ development package); its SDL3.dll copied next to the exe by the build - the window, the keyboard, the mouse and game controllers | zlib - below |
| SDL_GameControllerDB, commit 8b2d1a7 (2022-09-06) - https://github.com/mdqinc/SDL_GameControllerDB | gamecontrollerdb.txt, downloaded at configure time and copied into the game folder by the build | zlib - https://github.com/mdqinc/SDL_GameControllerDB/blob/8b2d1a791c8e5004c736e5137699e8e97ae558c5/LICENSE |
| Dear ImGui 1.91.9b, docking branch (Omar Cornut) - https://github.com/ocornut/imgui | downloaded at configure time (FetchContent); the core, its SDL3 platform backend and Direct3D 9 renderer backend are built into the exe (the level editor's UI) | MIT - below |
| ImGuiColorTextEdit, commit e09ea63 (Johan A. Goossens) - https://github.com/goossens/ImGuiColorTextEdit | downloaded at configure time (FetchContent, SHA-256 checked); its TextEditor.cpp built into the level editor plugin (the Script panel's text editor) | MIT - below |
| Inter 4.1 (The Inter Project Authors) - https://github.com/rsms/inter | downloaded at configure time (FetchContent); Inter-Regular and Inter-SemiBold compressed into the exe (the level editor's UI font) | SIL Open Font License 1.1 - below |
| JetBrains Mono 2.304 (The JetBrains Mono Project Authors) - https://github.com/JetBrains/JetBrainsMono | downloaded at configure time (FetchContent); JetBrainsMono-Regular compressed into the exe (the level editor's numbers and names) | SIL Open Font License 1.1 - below |
| Anton (The Anton Project Authors), IBM Plex Mono and IBM Plex Sans (IBM Corp.) - from https://github.com/google/fonts (ofl/anton, ofl/ibmplexmono, ofl/ibmplexsans), 2026-10-26 | tools/pipeline/fonts/*.ttf, copied into the data overlay's frontend\fonts by make_menu_level.ts (the new front end's display, mono and body faces; IBMPlexSans-Regular.ttf is the variable IBMPlexSans[wdth,wght].ttf renamed) | SIL Open Font License 1.1 - tools/pipeline/fonts/OFL-*.txt |
| Permanent Marker (Copyright (c) 2010 by Font Diner, Inc.) - from https://github.com/google/fonts (apache/permanentmarker), 2026-12-17 | src/app/fonts/PermanentMarker-Regular.ttf, unmodified, built into the exe (src/app/start_up.rc: the start-up animation's tape labels) | Apache License 2.0 - src/app/fonts/LICENSE-PermanentMarker.txt |
| stb_image_write 1.16 (Sean Barrett) - https://github.com/nothings/stb, commit 1ee679c | downloaded at configure time (FetchContent); built into the exe: the screenshot key's PNG writer, and the Vulkan renderer's JPEG writer (the screen shot script command) | public domain or MIT, at the user's choice - MIT below |
| stb_image 2.27 (Sean Barrett) - https://github.com/nothings/stb, commit 1ee679c | downloaded at configure time (FetchContent); built into the exe, PNG only: the level editor's level card picture read back | public domain or MIT, at the user's choice - MIT below (the same terms as stb_image_write's) |
| LZHAM 1.0 (Richard Geldreich, Jr.) - https://github.com/richgel999/lzham_codec, commit d379b1f | downloaded at configure time (FetchContent, SHA-256 checked); built into the exe: THUGPRO's network compression (method 3, the THUGPRO peer mode) | public domain (dedicated by its author on 2020-09-15; releases before that were MIT) - below |
| Microsoft Visual C++ runtime (Microsoft) - the compiler's redist folder (`VC\Redist\MSVC\<version>\<arch>\Microsoft.VC*.CRT`) | not downloaded: a Release build copies `vcruntime140.dll`, `msvcp140.dll` (and on 64-bit `vcruntime140_1.dll`) next to the exe - the exe and the level editor plugin link the C runtime as a DLL (`src/app/CMakeLists.txt`); a Debug build uses Visual Studio's own debug runtime, which is not redistributable | the Visual Studio licence terms' "Distributable Code": the files of the redist folder may be distributed with an application built with Visual Studio |
| Microsoft.DXSDK.D3DX 9.29.952.8 (Microsoft) - https://www.nuget.org/packages/Microsoft.DXSDK.D3DX | downloaded at configure time (FetchContent, SHA-256 checked): its headers and import library are used by the game (`src/gpu_d3d9/d3dx.cpp` is the only place that calls D3DX9), and its `D3DX9_43.dll` (the DirectX SDK June 2010's runtime) is copied next to the exe | Microsoft Software License Terms "MICROSOFT DXSDK.D3DX" (the package's LICENSE.txt): use to develop and test on Windows; the listed DLLs may be redistributed in object form with an application that adds significant functionality, provided end users agree to terms protecting Microsoft at least as much and the distributor indemnifies Microsoft; no reverse engineering, no use of Microsoft's trademarks; the package's NOTICE.md lists its third-party parts (IJG jpeglib, libpng and others, with their notices) |
| Vulkan-Headers 1.4.304 (The Khronos Group) - https://github.com/KhronosGroup/Vulkan-Headers, tag v1.4.304 | downloaded at configure time (FetchContent, SHA-256 checked; `cmake/vulkan_libraries.cmake`): the Vulkan API's headers, used by the Vulkan renderer (`src/gpu_vulkan`) | Apache-2.0 (some files also MIT) - below |
| volk 1.4.304 (Arseny Kapoulkine) - https://github.com/zeux/volk, tag 1.4.304 | downloaded at configure time (FetchContent, SHA-256 checked); built into the exe: opens the system's Vulkan loader at run time | MIT - below |
| Vulkan Memory Allocator 3.2.1 (Advanced Micro Devices) - https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator, tag v3.2.1 | downloaded at configure time (FetchContent, SHA-256 checked): the Vulkan renderer's device memory (its implementation compiled once, `cmake/vulkan_libraries.cmake`) | MIT - below |
| glslang (The Khronos Group and contributors), Vulkan SDK 1.4.304.0 release - https://github.com/KhronosGroup/glslang, tag vulkan-sdk-1.4.304.0 | downloaded at configure time (FetchContent, SHA-256 checked; `cmake/vulkan_libraries.cmake`): its GLSL front end and SPIR-V back end (no HLSL, no optimiser, no programs) compile the Vulkan renderer's fixed-function emulation shaders at run time (`src/gpu_vulkan/glsl_compiler.cpp`) | BSD 3-clause (the core), with parts under BSD 2-clause, MIT, Apache-2.0 and NVIDIA's preprocessor licence - below |
| SPIRV-Tools and SPIRV-Headers (The Khronos Group), Vulkan SDK 1.4.304.0 release - https://github.com/KhronosGroup/SPIRV-Tools, https://github.com/KhronosGroup/SPIRV-Headers, tag vulkan-sdk-1.4.304.0 | downloaded at configure time (FetchContent, SHA-256 checked) when `THUG2_SPIRV_VALIDATOR` is on and Python 3 is found: the SPIR-V validator, linked only by the check program `thug2_ff_shader_check` (nothing of it is in the game) | SPIRV-Tools: Apache-2.0; SPIRV-Headers: the Khronos MIT-style licence (some files Apache-2.0) - below |
| GameSpy SDK (December 2007 release, common 2.06; IGN Entertainment's 2011 open-source release) - https://github.com/nitrocaster/GameSpy, commit d1deb2d | downloaded at configure time (FetchContent, SHA-256 checked; `cmake/gamespy_sdk.cmake` changes it in a few places, listed there and in docs/gamespy.md: the peer SDK's chat server name a variable, the chat SDK's nick rules as the game's copy of the SDK had them, and for 64-bit builds the peer's callback addresses kept pointer-sized and GP's index-through-a-pointer casts through `intptr_t`); the modules the game uses built into the exe | BSD 3-clause - below. Its MD5 (md5c.c) is "derived from the RSA Data Security, Inc. MD5 Message-Digest Algorithm" (RSA's notice, in md5.h) |
| FFmpeg 7.1.5 (the FFmpeg developers) - https://ffmpeg.org/, tag n7.1.5 | **separate DLLs**, not linked into the exe: `avutil-59.dll`, `avcodec-61.dll`, `avformat-61.dll`, `swscale-8.dll`, built from the unmodified release source by `tools/ffmpeg/build_ffmpeg.ts` and loaded by name at run time (`src/media_ffmpeg`); only FFmpeg's headers are fetched at configure time (`cmake/ffmpeg.cmake`, SHA-256 checked). Both the 32-bit and the 64-bit build use them for the movies and the music / sound streams, and to save a demo as a video (the MP4 muxer and the h264_nvenc, h264_mf and mpeg4 encoders - no x264) | LGPL 2.1 or later (no GPL, no non-free parts) - below |
| nv-codec-headers n12.1.14.0 (FFmpeg's copy of NVIDIA's Video Codec SDK headers) - https://github.com/FFmpeg/nv-codec-headers, tag n12.1.14.0 | downloaded by `tools/ffmpeg/build_ffmpeg.ts` (SHA-256 checked) and compiled into `avcodec-61.dll` (the h264_nvenc encoder: header only - NVIDIA's driver DLL is loaded at run time, nothing of NVIDIA's is shipped) | MIT - below |
| NeverScript (byxor), THUG2 fork by violetvandal - https://github.com/violetvandal/NeverScript (commit 73fe0f9), with our changes in our fork https://github.com/CanuckAussieKev/NeverScript (branch `thug2`) | downloaded at build time into `out/neverscript/src` by `tools/build_neverscript.ps1` (a tool, not part of the game; nothing of it is in this repo); our fork's release build `ns-windows-amd64.exe` (release `thug2-v1`, SHA-256 checked) is shipped as `editor-tools\ns.exe` beside the exe by `tools/editor_tools.ts` (the level editor's Import Level runs it through the converters) | no licence; the original author's permission - below |
| Node.js 24.11.1 (Node.js contributors) - https://nodejs.org/, `node-v24.11.1-win-x64.zip` | downloaded by `tools/editor_tools.ts` (SHA-256 pinned and checked against nodejs.org's SHASUMS256.txt): its `node.exe` is shipped unmodified as `editor-tools\node.exe` beside the exe, with its `LICENSE` as `editor-tools\LICENSE.node.txt` - the level editor's Import Level runs the level converters with it (a separate program, started as a child process) | MIT, with the licences of the parts Node.js bundles - all in `editor-tools\LICENSE.node.txt` |
| The level converters and the content pipeline (thug2-level-converter-core, thug2-thugpro-compat, thug2-thps2 / -thps3 / -thps4 / -thug1 / -thaw / -thp8 / -thpg-level-converter, thug2-content-pipeline, anteara-mod) - https://github.com/CanuckAussieKev | this project's own repositories, installed into `editor-tools\` by `tools/editor_tools.ts` (`npm ci --omit=dev` at the commits the pipeline pins) | each repository's own licence and notices (its LICENSE and THIRD_PARTY_NOTICES.md, kept in the installed copy) |
| go-difflib 1.0.0 (Patrick Mezard) | downloaded by Go when building NeverScript (`tools/build_neverscript.ps1`) | BSD 3-clause - https://github.com/pmezard/go-difflib/blob/v1.0.0/LICENSE |
| AMD FSR SDK 2.4.0 (Advanced Micro Devices) - https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK, tag v2.4.0 (commit 7539ae8) | downloaded at configure time (`cmake/upscalers.cmake`, each file SHA-256 checked; 64-bit Windows builds, `THUG2_FSR`): the C API's headers (`ffx_api.h`, `ffx_api_types.h`, `vk/ffx_api_vk.h`, `ffx_upscale.h`; for frame generation `ffx_framegeneration.h`, `ffx_framegeneration_api_types.h`, `vk/ffx_api_framegeneration_vk.h`) compiled into the Vulkan renderer, and the signed prebuilt `amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll` (FSR 3.1.6 / FSR 4.1) and `amd_fidelityfx_framegeneration_vk.dll` (FSR 3.1.7 / FSR 4 frame generation) copied next to the exe and loaded by name at run time (`[Graphics] upscaler=fsr`, `frame_generation`) | the headers: MIT (in each file - below); the DLLs: AMD's binary licence (the SDK's `docs/license.md`, copied with them as `amd_fidelityfx_license.md`): redistribution in binary form allowed with its notice and disclaimers, no reverse engineering - below |
| NVIDIA Streamline 2.14.16 (NVIDIA Corporation) - https://github.com/NVIDIA-RTX/Streamline, release v2.14.16 (`streamline-sdk-v2.14.16.zip`) | downloaded at configure time (`cmake/upscalers.cmake`, SHA-256 checked; 64-bit Windows builds, `THUG2_DLSS`); only its headers and these files are taken out: `sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll`, `sl.dlss_d.dll`, `sl.dlss_g.dll`, `sl.reflex.dll`, `sl.pcl.dll` (signed, copied next to the exe with its licence as `streamline_license.txt`, loaded by name at run time and their signature checked - `[Graphics] upscaler=dlss`, `frame_generation`, `reflex`) | MIT (Streamline's `license.txt`) - below |
| NVIDIA DLSS Frame Generation (NGX) 310.9.16 - `nvngx_dlssg.dll`; NVIDIA Reflex - `NvLowLatencyVk.dll`; both from the Streamline release above | copied next to the exe with Streamline (loaded by it, not by the game's code; `[Graphics] frame_generation`, `reflex`) | `nvngx_dlssg.dll`: the NVIDIA RTX SDKs licence as for DLSS below (`nvngx_dlss.license.txt`); `NvLowLatencyVk.dll`: the NVIDIA SDK licence with its Reflex Low Latency supplement (`reflex.license.txt` in the release, kept beside it): distributed in object code as part of an application, NVIDIA Reflex credited where its feature is offered (the Options screen's "NVIDIA Reflex") - below |
| NVIDIA DLSS (NGX) Super Resolution / DLAA 310.9.16 and Ray Reconstruction - `nvngx_dlss.dll`, `nvngx_dlssd.dll`, from the Streamline release above | copied next to the exe with Streamline (loaded by it, not by the game's code) | the NVIDIA RTX SDKs licence (`nvngx_dlss.license.txt` in the release, kept beside the DLLs): may be distributed in object code as part of an application (not on its own), under terms at least as protective; no reverse engineering; the application must not make the SDK subject to an open-source licence (the DLLs are fetched at build time, never in this repository); NVIDIA's attribution: DLSS credited in the application's credits / about text - below |


The submodules tools/pipeline and tools/anteara (separate repositories) list their own third-party parts in their
THIRD_PARTY_NOTICES.md (CPython-derived helpers under the PSF licence; the pipeline's fonts).

## PartyMod v1.0.4 (PARTYMANX) (MIT)

Source: https://github.com/PARTYMANX/partymod-thug2 (v1.0.4)

```
MIT License

Copyright (c) 2024 PARTYMANX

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

## NeverScript (byxor; THUG2 fork by violetvandal)

Source: https://github.com/violetvandal/NeverScript (commit 73fe0f9) - violetvandal's THUG2 fork of
https://github.com/byxor/NeverScript by byxor (Brandon Ibbotson) and contributors. Neither has a licence file; the
original's README (kept in the fork) says:

> Feel free to fork the repo and make as many changes/improvements as you like. There's no license, you don't owe
> me a thing.

Downloaded at build time by `tools/build_neverscript.ps1` (a clone at the pinned commit into `out/neverscript/src`);
no NeverScript source is in this repository. Our own changes to it (`-lenient`, a build workflow) are commits in our
fork, https://github.com/CanuckAussieKev/NeverScript (docs/neverscript.md).

Thanks to byxor for the compiler and decompiler, and to violetvandal for making them work with THUG2.

## thps-formats (Morten1337) (MIT)

Source: https://github.com/Morten1337/thps-formats (commit e0a6e06), MIT licence (its pyproject.toml; author "MK").
Its experimental RenderWare reader for THPS3 (`thps_formats/experimental/chunky.py`, `enums.py`) was read as
documentation for thug2-thps3-level-converter/thps3_levels (the chunk ids, the geometry and atomic sector field order); no code was copied.
Thanks to Morten1337.

```
MIT License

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

## SDL3 3.2.30 (Sam Lantinga and contributors) (zlib)

Source: https://github.com/libsdl-org/SDL (release-3.2.30, LICENSE.txt)

```
Copyright (C) 1997-2025 Sam Lantinga <slouken@libsdl.org>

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

## Dear ImGui 1.91.9b, docking branch (Omar Cornut) (MIT)

Source: https://github.com/ocornut/imgui (tag v1.91.9b-docking)

```
The MIT License (MIT)

Copyright (c) 2014-2025 Omar Cornut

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

## ImGuiColorTextEdit (Johan A. Goossens) (MIT)

Source: https://github.com/goossens/ImGuiColorTextEdit (commit e09ea63411deff13e508ddba9ac19eeeb6a81ecd)

```
MIT License

Copyright (c) 2024-2025 Johan A. Goossens. All rights reserved.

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

## Microsoft GSL 4.2.0 (Microsoft) (MIT)

Source: https://github.com/microsoft/GSL (tag v4.2.0), the C++ Core Guidelines' support library: downloaded at
configure time (header-only), not stored in this repository.

```
Copyright (c) 2015 Microsoft Corporation. All rights reserved.

This code is licensed under the MIT License (MIT).

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## stb_image_write 1.16 (Sean Barrett) (MIT)

Source: https://github.com/nothings/stb (commit 1ee679ca2ef753a528db5ba6801e1067b40481b8). The files offer two licences
("choose whichever you prefer"): public domain (Unlicense) or MIT. Under the MIT one:

```
MIT License

Copyright (c) 2017 Sean Barrett

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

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

## Inter 4.1 and JetBrains Mono 2.304 (SIL Open Font License 1.1)

Inter: https://github.com/rsms/inter (release v4.1) - Copyright (c) 2016 The Inter Project Authors (https://github.com/rsms/inter).

JetBrains Mono: https://github.com/JetBrains/JetBrainsMono (release v2.304) - Copyright 2020 The JetBrains Mono Project Authors (https://github.com/JetBrains/JetBrainsMono).

The fonts are embedded unmodified (compressed) in the exe; they are not sold by themselves. Both are licensed under the SIL Open Font License, Version 1.1:

```
-----------------------------------------------------------
SIL OPEN FONT LICENSE Version 1.1 - 26 February 2007
-----------------------------------------------------------

PREAMBLE
The goals of the Open Font License (OFL) are to stimulate worldwide
development of collaborative font projects, to support the font creation
efforts of academic and linguistic communities, and to provide a free and
open framework in which fonts may be shared and improved in partnership
with others.

The OFL allows the licensed fonts to be used, studied, modified and
redistributed freely as long as they are not sold by themselves. The
fonts, including any derivative works, can be bundled, embedded, 
redistributed and/or sold with any software provided that any reserved
names are not used by derivative works. The fonts and derivatives,
however, cannot be released under any other type of license. The
requirement for fonts to remain under this license does not apply
to any document created using the fonts or their derivatives.

DEFINITIONS
"Font Software" refers to the set of files released by the Copyright
Holder(s) under this license and clearly marked as such. This may
include source files, build scripts and documentation.

"Reserved Font Name" refers to any names specified as such after the
copyright statement(s).

"Original Version" refers to the collection of Font Software components as
distributed by the Copyright Holder(s).

"Modified Version" refers to any derivative made by adding to, deleting,
or substituting -- in part or in whole -- any of the components of the
Original Version, by changing formats or by porting the Font Software to a
new environment.

"Author" refers to any designer, engineer, programmer, technical
writer or other person who contributed to the Font Software.

PERMISSION & CONDITIONS
Permission is hereby granted, free of charge, to any person obtaining
a copy of the Font Software, to use, study, copy, merge, embed, modify,
redistribute, and sell modified and unmodified copies of the Font
Software, subject to the following conditions:

1) Neither the Font Software nor any of its individual components,
in Original or Modified Versions, may be sold by itself.

2) Original or Modified Versions of the Font Software may be bundled,
redistributed and/or sold with any software, provided that each copy
contains the above copyright notice and this license. These can be
included either as stand-alone text files, human-readable headers or
in the appropriate machine-readable metadata fields within text or
binary files as long as those fields can be easily viewed by the user.

3) No Modified Version of the Font Software may use the Reserved Font
Name(s) unless explicit written permission is granted by the corresponding
Copyright Holder. This restriction only applies to the primary font name as
presented to the users.

4) The name(s) of the Copyright Holder(s) or the Author(s) of the Font
Software shall not be used to promote, endorse or advertise any
Modified Version, except to acknowledge the contribution(s) of the
Copyright Holder(s) and the Author(s) or with their explicit written
permission.

5) The Font Software, modified or unmodified, in part or in whole,
must be distributed entirely under this license, and must not be
distributed under any other license. The requirement for fonts to
remain under this license does not apply to any document created
using the Font Software.

TERMINATION
This license becomes null and void if any of the above conditions are
not met.

DISCLAIMER
THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL THE
COPYRIGHT HOLDER BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL
DAMAGES, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM
OTHER DEALINGS IN THE FONT SOFTWARE.
```

## Vulkan-Headers 1.4.304 (The Khronos Group) (Apache-2.0)

Source: https://github.com/KhronosGroup/Vulkan-Headers (tag v1.4.304)

```
Copyright 2015-2023 The Khronos Group Inc.

Files in this repository fall under one of these licenses:

- `Apache-2.0`
- `MIT`

Note: With the exception of `parse_dependency.py` the files using `MIT` license
also fall under `Apache-2.0`. Example:

SPDX-License-Identifier: Apache-2.0 OR MIT
```

The full text of the Apache License 2.0: https://www.apache.org/licenses/LICENSE-2.0 (the repository's
LICENSES/Apache-2.0.txt).

## volk 1.4.304 (Arseny Kapoulkine) (MIT)

Source: https://github.com/zeux/volk (tag 1.4.304)

```
Copyright (c) 2018-2024 Arseny Kapoulkine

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

## Vulkan Memory Allocator 3.2.1 (Advanced Micro Devices) (MIT)

Source: https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator (tag v3.2.1)

```
Copyright (c) 2017-2025 Advanced Micro Devices, Inc. All rights reserved.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## glslang (The Khronos Group and contributors) (BSD 3-clause and others)

Source: https://github.com/KhronosGroup/glslang (tag vulkan-sdk-1.4.304.0). The repository's LICENSE.txt: the core of
glslang (without the preprocessor) is under the 3-clause BSD licence below; other files are under the 2-clause BSD
licence, the MIT licence and the Apache License 2.0, and the preprocessor is also under NVIDIA's 2002 licence (it allows
use, reproduction, modification and redistribution with NVIDIA's copyright notice, the licence and its disclaimers kept
in redistributions). The full texts:
https://github.com/KhronosGroup/glslang/blob/vulkan-sdk-1.4.304.0/LICENSE.txt

```
Copyright (C) 2015-2018 Google, Inc.
Copyright (C) <various other dates and companies>

All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions
are met:

   Redistributions of source code must retain the above copyright
   notice, this list of conditions and the following disclaimer.

   Redistributions in binary form must reproduce the above
   copyright notice, this list of conditions and the following
   disclaimer in the documentation and/or other materials provided
   with the distribution.

   Neither the name of 3Dlabs Inc. Ltd. nor the names of its
   contributors may be used to endorse or promote products derived
   from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE
COPYRIGHT HOLDERS OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT,
INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING,
BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN
ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

## SPIRV-Tools and SPIRV-Headers (The Khronos Group) (Apache-2.0; MIT-style)

Sources: https://github.com/KhronosGroup/SPIRV-Tools and https://github.com/KhronosGroup/SPIRV-Headers (tag
vulkan-sdk-1.4.304.0). Only the check program links them. SPIRV-Tools is under the Apache License 2.0
(https://www.apache.org/licenses/LICENSE-2.0, the repository's LICENSE). SPIRV-Headers' files are under the licence
below, except those its LICENSE file names (Apache-2.0):

```
Copyright (c) 2015-2024 The Khronos Group Inc.

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and/or associated documentation files (the
"Materials"), to deal in the Materials without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Materials, and to
permit persons to whom the Materials are furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be included
in all copies or substantial portions of the Materials.

MODIFICATIONS TO THIS FILE MAY MEAN IT NO LONGER ACCURATELY REFLECTS
KHRONOS STANDARDS. THE UNMODIFIED, NORMATIVE VERSIONS OF KHRONOS
SPECIFICATIONS AND HEADER INFORMATION ARE LOCATED AT
   https://www.khronos.org/registry/

THE MATERIALS ARE PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
MATERIALS OR THE USE OR OTHER DEALINGS IN THE MATERIALS.
```

## GameSpy SDK (IGN Entertainment) (BSD 3-clause)

Source: https://github.com/nitrocaster/GameSpy (commit d1deb2d1a951cf77933dda040b8d311cc09815a7, license.txt)

```
Copyright (c) 2011, IGN Entertainment, Inc. ("IGN")
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

- Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.
- Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.
- Neither the name of IGN nor the names of its contributors may be used to
  endorse or promote products derived from this software without specific
  prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
POSSIBILITY OF SUCH DAMAGE.
```

Its MD5 implementation (md5c.c / md5.h) is RSA Data Security, Inc.'s reference: "derived from the RSA Data Security,
Inc. MD5 Message-Digest Algorithm" (the notice is kept in md5.h).

## LZHAM 1.0 (Richard Geldreich, Jr.) (public domain)

Source: https://github.com/richgel999/lzham_codec (commit d379b1f9121e2197881c61cfc4713c78848bdfe7, LZHAM_DLL_VERSION
0x1010). Its LICENSE: "THIS SOFTWARE IS IN THE PUBLIC DOMAIN ... EXPLICITLY AND OVERTLY RELEASED AND CONTRIBUTED TO THE
PUBLIC DOMAIN, PERMANENTLY, IRREVOCABLY AND UNCONDITIONALLY WAIVING ANY AND ALL CLAIM OF COPYRIGHT, IN PERPETUITY ON
SEPTEMBER 15, 2020", with its fallback clauses ("MAY BE FREELY USED, DERIVED FROM, EXECUTED, LINKED WITH, MODIFIED AND
DISTRIBUTED FOR ANY PURPOSE ... WITH NO ATTRIBUTION") and no warranty ("THE SOFTWARE IS PROVIDED "AS IS", WITHOUT
WARRANTY OF ANY KIND"). Earlier releases (the copy THUGPRO builds in) were under the MIT licence; the codec and its
stream format are the same.

## FFmpeg 7.1.5 (the FFmpeg developers) (LGPL 2.1 or later)

Source: the release tarball https://ffmpeg.org/releases/ffmpeg-7.1.5.tar.xz (git tag n7.1.5), SHA-256
`de668509caf9e35e3cd162473441fdb29538c6d96ed080292b3cf9e6fc5d558f`. The DLLs are built from it **unmodified**
(no patches) by `tools/ffmpeg/build_ffmpeg.ts` with the mingw-w64 GCC cross compiler (`node tools/ffmpeg/build_ffmpeg.ts
[--arch x86|x64]`, on Linux or inside WSL; the build is repeatable), so anyone can rebuild the very same DLLs from that
source. configure's flags:

```
--prefix=/thug2-ffmpeg --enable-cross-compile --target-os=mingw32 --arch=<i686|x86_64>
--cross-prefix=<i686|x86_64>-w64-mingw32- --cc=<i686|x86_64>-w64-mingw32-gcc-win32
--enable-shared --disable-static --disable-everything --disable-autodetect --disable-programs --disable-doc
--disable-network --disable-avdevice --disable-avfilter --disable-swresample --disable-x86asm --disable-debug
--enable-w32threads --enable-protocol=file --enable-demuxer=bink,mov,mpegps,mpegvideo
--enable-decoder=bink,binkaudio_dct,binkaudio_rdft,h264,mpeg4,mpeg1video,mpeg2video,mp2
--enable-parser=h264,mpeg4video,mpegvideo,mpegaudio --enable-muxer=mp4
--enable-encoder=h264_nvenc,h264_mf,mpeg4 --enable-mediafoundation --enable-ffnvcodec --enable-nvenc
--pkg-config=<a stand-in that answers for nv-codec-headers> --extra-ldflags=-static-libgcc
```

Only the libraries libavutil, libavcodec, libavformat and libswscale (the frames' colours and sizes) are built, with the
Bink demuxer and the Bink video and audio decoders (the movies), the MPEG program stream and raw MPEG video demuxers with
the MPEG-1 / MPEG-2 video and MP2 audio decoders (a ported career's movies: THPS3's), and for a demo saved as a video the file protocol, the MP4
muxer and three encoders - NVIDIA's hardware H.264 (h264_nvenc, through nv-codec-headers, MIT - below), Windows' Media
Foundation H.264 (h264_mf: the system's own encoder, nothing added) and FFmpeg's own MPEG-4 part 2 (mpeg4) - with the
MP4 demuxer and the H.264 / MPEG-4 decoders to read a video back. `--enable-gpl` and `--enable-nonfree` are not used.
The game does not link FFmpeg: it loads the four DLLs by name at run time, so they stay separate, replaceable
libraries. To use another build, put LGPL builds of the same major versions (libavutil 59, libavcodec 61, libavformat 61,
libswscale 8) under the same file names next to the exe, in place of ours; the game works with them without being
rebuilt. The licence below is the release's own COPYING.LGPLv2.1.

```
                  GNU LESSER GENERAL PUBLIC LICENSE
                       Version 2.1, February 1999

 Copyright (C) 1991, 1999 Free Software Foundation, Inc.
 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 Everyone is permitted to copy and distribute verbatim copies
 of this license document, but changing it is not allowed.

[This is the first released version of the Lesser GPL.  It also counts
 as the successor of the GNU Library Public License, version 2, hence
 the version number 2.1.]

                            Preamble

  The licenses for most software are designed to take away your
freedom to share and change it.  By contrast, the GNU General Public
Licenses are intended to guarantee your freedom to share and change
free software--to make sure the software is free for all its users.

  This license, the Lesser General Public License, applies to some
specially designated software packages--typically libraries--of the
Free Software Foundation and other authors who decide to use it.  You
can use it too, but we suggest you first think carefully about whether
this license or the ordinary General Public License is the better
strategy to use in any particular case, based on the explanations below.

  When we speak of free software, we are referring to freedom of use,
not price.  Our General Public Licenses are designed to make sure that
you have the freedom to distribute copies of free software (and charge
for this service if you wish); that you receive source code or can get
it if you want it; that you can change the software and use pieces of
it in new free programs; and that you are informed that you can do
these things.

  To protect your rights, we need to make restrictions that forbid
distributors to deny you these rights or to ask you to surrender these
rights.  These restrictions translate to certain responsibilities for
you if you distribute copies of the library or if you modify it.

  For example, if you distribute copies of the library, whether gratis
or for a fee, you must give the recipients all the rights that we gave
you.  You must make sure that they, too, receive or can get the source
code.  If you link other code with the library, you must provide
complete object files to the recipients, so that they can relink them
with the library after making changes to the library and recompiling
it.  And you must show them these terms so they know their rights.

  We protect your rights with a two-step method: (1) we copyright the
library, and (2) we offer you this license, which gives you legal
permission to copy, distribute and/or modify the library.

  To protect each distributor, we want to make it very clear that
there is no warranty for the free library.  Also, if the library is
modified by someone else and passed on, the recipients should know
that what they have is not the original version, so that the original
author's reputation will not be affected by problems that might be
introduced by others.

  Finally, software patents pose a constant threat to the existence of
any free program.  We wish to make sure that a company cannot
effectively restrict the users of a free program by obtaining a
restrictive license from a patent holder.  Therefore, we insist that
any patent license obtained for a version of the library must be
consistent with the full freedom of use specified in this license.

  Most GNU software, including some libraries, is covered by the
ordinary GNU General Public License.  This license, the GNU Lesser
General Public License, applies to certain designated libraries, and
is quite different from the ordinary General Public License.  We use
this license for certain libraries in order to permit linking those
libraries into non-free programs.

  When a program is linked with a library, whether statically or using
a shared library, the combination of the two is legally speaking a
combined work, a derivative of the original library.  The ordinary
General Public License therefore permits such linking only if the
entire combination fits its criteria of freedom.  The Lesser General
Public License permits more lax criteria for linking other code with
the library.

  We call this license the "Lesser" General Public License because it
does Less to protect the user's freedom than the ordinary General
Public License.  It also provides other free software developers Less
of an advantage over competing non-free programs.  These disadvantages
are the reason we use the ordinary General Public License for many
libraries.  However, the Lesser license provides advantages in certain
special circumstances.

  For example, on rare occasions, there may be a special need to
encourage the widest possible use of a certain library, so that it becomes
a de-facto standard.  To achieve this, non-free programs must be
allowed to use the library.  A more frequent case is that a free
library does the same job as widely used non-free libraries.  In this
case, there is little to gain by limiting the free library to free
software only, so we use the Lesser General Public License.

  In other cases, permission to use a particular library in non-free
programs enables a greater number of people to use a large body of
free software.  For example, permission to use the GNU C Library in
non-free programs enables many more people to use the whole GNU
operating system, as well as its variant, the GNU/Linux operating
system.

  Although the Lesser General Public License is Less protective of the
users' freedom, it does ensure that the user of a program that is
linked with the Library has the freedom and the wherewithal to run
that program using a modified version of the Library.

  The precise terms and conditions for copying, distribution and
modification follow.  Pay close attention to the difference between a
"work based on the library" and a "work that uses the library".  The
former contains code derived from the library, whereas the latter must
be combined with the library in order to run.

                  GNU LESSER GENERAL PUBLIC LICENSE
   TERMS AND CONDITIONS FOR COPYING, DISTRIBUTION AND MODIFICATION

  0. This License Agreement applies to any software library or other
program which contains a notice placed by the copyright holder or
other authorized party saying it may be distributed under the terms of
this Lesser General Public License (also called "this License").
Each licensee is addressed as "you".

  A "library" means a collection of software functions and/or data
prepared so as to be conveniently linked with application programs
(which use some of those functions and data) to form executables.

  The "Library", below, refers to any such software library or work
which has been distributed under these terms.  A "work based on the
Library" means either the Library or any derivative work under
copyright law: that is to say, a work containing the Library or a
portion of it, either verbatim or with modifications and/or translated
straightforwardly into another language.  (Hereinafter, translation is
included without limitation in the term "modification".)

  "Source code" for a work means the preferred form of the work for
making modifications to it.  For a library, complete source code means
all the source code for all modules it contains, plus any associated
interface definition files, plus the scripts used to control compilation
and installation of the library.

  Activities other than copying, distribution and modification are not
covered by this License; they are outside its scope.  The act of
running a program using the Library is not restricted, and output from
such a program is covered only if its contents constitute a work based
on the Library (independent of the use of the Library in a tool for
writing it).  Whether that is true depends on what the Library does
and what the program that uses the Library does.

  1. You may copy and distribute verbatim copies of the Library's
complete source code as you receive it, in any medium, provided that
you conspicuously and appropriately publish on each copy an
appropriate copyright notice and disclaimer of warranty; keep intact
all the notices that refer to this License and to the absence of any
warranty; and distribute a copy of this License along with the
Library.

  You may charge a fee for the physical act of transferring a copy,
and you may at your option offer warranty protection in exchange for a
fee.

  2. You may modify your copy or copies of the Library or any portion
of it, thus forming a work based on the Library, and copy and
distribute such modifications or work under the terms of Section 1
above, provided that you also meet all of these conditions:

    a) The modified work must itself be a software library.

    b) You must cause the files modified to carry prominent notices
    stating that you changed the files and the date of any change.

    c) You must cause the whole of the work to be licensed at no
    charge to all third parties under the terms of this License.

    d) If a facility in the modified Library refers to a function or a
    table of data to be supplied by an application program that uses
    the facility, other than as an argument passed when the facility
    is invoked, then you must make a good faith effort to ensure that,
    in the event an application does not supply such function or
    table, the facility still operates, and performs whatever part of
    its purpose remains meaningful.

    (For example, a function in a library to compute square roots has
    a purpose that is entirely well-defined independent of the
    application.  Therefore, Subsection 2d requires that any
    application-supplied function or table used by this function must
    be optional: if the application does not supply it, the square
    root function must still compute square roots.)

These requirements apply to the modified work as a whole.  If
identifiable sections of that work are not derived from the Library,
and can be reasonably considered independent and separate works in
themselves, then this License, and its terms, do not apply to those
sections when you distribute them as separate works.  But when you
distribute the same sections as part of a whole which is a work based
on the Library, the distribution of the whole must be on the terms of
this License, whose permissions for other licensees extend to the
entire whole, and thus to each and every part regardless of who wrote
it.

Thus, it is not the intent of this section to claim rights or contest
your rights to work written entirely by you; rather, the intent is to
exercise the right to control the distribution of derivative or
collective works based on the Library.

In addition, mere aggregation of another work not based on the Library
with the Library (or with a work based on the Library) on a volume of
a storage or distribution medium does not bring the other work under
the scope of this License.

  3. You may opt to apply the terms of the ordinary GNU General Public
License instead of this License to a given copy of the Library.  To do
this, you must alter all the notices that refer to this License, so
that they refer to the ordinary GNU General Public License, version 2,
instead of to this License.  (If a newer version than version 2 of the
ordinary GNU General Public License has appeared, then you can specify
that version instead if you wish.)  Do not make any other change in
these notices.

  Once this change is made in a given copy, it is irreversible for
that copy, so the ordinary GNU General Public License applies to all
subsequent copies and derivative works made from that copy.

  This option is useful when you wish to copy part of the code of
the Library into a program that is not a library.

  4. You may copy and distribute the Library (or a portion or
derivative of it, under Section 2) in object code or executable form
under the terms of Sections 1 and 2 above provided that you accompany
it with the complete corresponding machine-readable source code, which
must be distributed under the terms of Sections 1 and 2 above on a
medium customarily used for software interchange.

  If distribution of object code is made by offering access to copy
from a designated place, then offering equivalent access to copy the
source code from the same place satisfies the requirement to
distribute the source code, even though third parties are not
compelled to copy the source along with the object code.

  5. A program that contains no derivative of any portion of the
Library, but is designed to work with the Library by being compiled or
linked with it, is called a "work that uses the Library".  Such a
work, in isolation, is not a derivative work of the Library, and
therefore falls outside the scope of this License.

  However, linking a "work that uses the Library" with the Library
creates an executable that is a derivative of the Library (because it
contains portions of the Library), rather than a "work that uses the
library".  The executable is therefore covered by this License.
Section 6 states terms for distribution of such executables.

  When a "work that uses the Library" uses material from a header file
that is part of the Library, the object code for the work may be a
derivative work of the Library even though the source code is not.
Whether this is true is especially significant if the work can be
linked without the Library, or if the work is itself a library.  The
threshold for this to be true is not precisely defined by law.

  If such an object file uses only numerical parameters, data
structure layouts and accessors, and small macros and small inline
functions (ten lines or less in length), then the use of the object
file is unrestricted, regardless of whether it is legally a derivative
work.  (Executables containing this object code plus portions of the
Library will still fall under Section 6.)

  Otherwise, if the work is a derivative of the Library, you may
distribute the object code for the work under the terms of Section 6.
Any executables containing that work also fall under Section 6,
whether or not they are linked directly with the Library itself.

  6. As an exception to the Sections above, you may also combine or
link a "work that uses the Library" with the Library to produce a
work containing portions of the Library, and distribute that work
under terms of your choice, provided that the terms permit
modification of the work for the customer's own use and reverse
engineering for debugging such modifications.

  You must give prominent notice with each copy of the work that the
Library is used in it and that the Library and its use are covered by
this License.  You must supply a copy of this License.  If the work
during execution displays copyright notices, you must include the
copyright notice for the Library among them, as well as a reference
directing the user to the copy of this License.  Also, you must do one
of these things:

    a) Accompany the work with the complete corresponding
    machine-readable source code for the Library including whatever
    changes were used in the work (which must be distributed under
    Sections 1 and 2 above); and, if the work is an executable linked
    with the Library, with the complete machine-readable "work that
    uses the Library", as object code and/or source code, so that the
    user can modify the Library and then relink to produce a modified
    executable containing the modified Library.  (It is understood
    that the user who changes the contents of definitions files in the
    Library will not necessarily be able to recompile the application
    to use the modified definitions.)

    b) Use a suitable shared library mechanism for linking with the
    Library.  A suitable mechanism is one that (1) uses at run time a
    copy of the library already present on the user's computer system,
    rather than copying library functions into the executable, and (2)
    will operate properly with a modified version of the library, if
    the user installs one, as long as the modified version is
    interface-compatible with the version that the work was made with.

    c) Accompany the work with a written offer, valid for at
    least three years, to give the same user the materials
    specified in Subsection 6a, above, for a charge no more
    than the cost of performing this distribution.

    d) If distribution of the work is made by offering access to copy
    from a designated place, offer equivalent access to copy the above
    specified materials from the same place.

    e) Verify that the user has already received a copy of these
    materials or that you have already sent this user a copy.

  For an executable, the required form of the "work that uses the
Library" must include any data and utility programs needed for
reproducing the executable from it.  However, as a special exception,
the materials to be distributed need not include anything that is
normally distributed (in either source or binary form) with the major
components (compiler, kernel, and so on) of the operating system on
which the executable runs, unless that component itself accompanies
the executable.

  It may happen that this requirement contradicts the license
restrictions of other proprietary libraries that do not normally
accompany the operating system.  Such a contradiction means you cannot
use both them and the Library together in an executable that you
distribute.

  7. You may place library facilities that are a work based on the
Library side-by-side in a single library together with other library
facilities not covered by this License, and distribute such a combined
library, provided that the separate distribution of the work based on
the Library and of the other library facilities is otherwise
permitted, and provided that you do these two things:

    a) Accompany the combined library with a copy of the same work
    based on the Library, uncombined with any other library
    facilities.  This must be distributed under the terms of the
    Sections above.

    b) Give prominent notice with the combined library of the fact
    that part of it is a work based on the Library, and explaining
    where to find the accompanying uncombined form of the same work.

  8. You may not copy, modify, sublicense, link with, or distribute
the Library except as expressly provided under this License.  Any
attempt otherwise to copy, modify, sublicense, link with, or
distribute the Library is void, and will automatically terminate your
rights under this License.  However, parties who have received copies,
or rights, from you under this License will not have their licenses
terminated so long as such parties remain in full compliance.

  9. You are not required to accept this License, since you have not
signed it.  However, nothing else grants you permission to modify or
distribute the Library or its derivative works.  These actions are
prohibited by law if you do not accept this License.  Therefore, by
modifying or distributing the Library (or any work based on the
Library), you indicate your acceptance of this License to do so, and
all its terms and conditions for copying, distributing or modifying
the Library or works based on it.

  10. Each time you redistribute the Library (or any work based on the
Library), the recipient automatically receives a license from the
original licensor to copy, distribute, link with or modify the Library
subject to these terms and conditions.  You may not impose any further
restrictions on the recipients' exercise of the rights granted herein.
You are not responsible for enforcing compliance by third parties with
this License.

  11. If, as a consequence of a court judgment or allegation of patent
infringement or for any other reason (not limited to patent issues),
conditions are imposed on you (whether by court order, agreement or
otherwise) that contradict the conditions of this License, they do not
excuse you from the conditions of this License.  If you cannot
distribute so as to satisfy simultaneously your obligations under this
License and any other pertinent obligations, then as a consequence you
may not distribute the Library at all.  For example, if a patent
license would not permit royalty-free redistribution of the Library by
all those who receive copies directly or indirectly through you, then
the only way you could satisfy both it and this License would be to
refrain entirely from distribution of the Library.

If any portion of this section is held invalid or unenforceable under any
particular circumstance, the balance of the section is intended to apply,
and the section as a whole is intended to apply in other circumstances.

It is not the purpose of this section to induce you to infringe any
patents or other property right claims or to contest validity of any
such claims; this section has the sole purpose of protecting the
integrity of the free software distribution system which is
implemented by public license practices.  Many people have made
generous contributions to the wide range of software distributed
through that system in reliance on consistent application of that
system; it is up to the author/donor to decide if he or she is willing
to distribute software through any other system and a licensee cannot
impose that choice.

This section is intended to make thoroughly clear what is believed to
be a consequence of the rest of this License.

  12. If the distribution and/or use of the Library is restricted in
certain countries either by patents or by copyrighted interfaces, the
original copyright holder who places the Library under this License may add
an explicit geographical distribution limitation excluding those countries,
so that distribution is permitted only in or among countries not thus
excluded.  In such case, this License incorporates the limitation as if
written in the body of this License.

  13. The Free Software Foundation may publish revised and/or new
versions of the Lesser General Public License from time to time.
Such new versions will be similar in spirit to the present version,
but may differ in detail to address new problems or concerns.

Each version is given a distinguishing version number.  If the Library
specifies a version number of this License which applies to it and
"any later version", you have the option of following the terms and
conditions either of that version or of any later version published by
the Free Software Foundation.  If the Library does not specify a
license version number, you may choose any version ever published by
the Free Software Foundation.

  14. If you wish to incorporate parts of the Library into other free
programs whose distribution conditions are incompatible with these,
write to the author to ask for permission.  For software which is
copyrighted by the Free Software Foundation, write to the Free
Software Foundation; we sometimes make exceptions for this.  Our
decision will be guided by the two goals of preserving the free status
of all derivatives of our free software and of promoting the sharing
and reuse of software generally.

                            NO WARRANTY

  15. BECAUSE THE LIBRARY IS LICENSED FREE OF CHARGE, THERE IS NO
WARRANTY FOR THE LIBRARY, TO THE EXTENT PERMITTED BY APPLICABLE LAW.
EXCEPT WHEN OTHERWISE STATED IN WRITING THE COPYRIGHT HOLDERS AND/OR
OTHER PARTIES PROVIDE THE LIBRARY "AS IS" WITHOUT WARRANTY OF ANY
KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
PURPOSE.  THE ENTIRE RISK AS TO THE QUALITY AND PERFORMANCE OF THE
LIBRARY IS WITH YOU.  SHOULD THE LIBRARY PROVE DEFECTIVE, YOU ASSUME
THE COST OF ALL NECESSARY SERVICING, REPAIR OR CORRECTION.

  16. IN NO EVENT UNLESS REQUIRED BY APPLICABLE LAW OR AGREED TO IN
WRITING WILL ANY COPYRIGHT HOLDER, OR ANY OTHER PARTY WHO MAY MODIFY
AND/OR REDISTRIBUTE THE LIBRARY AS PERMITTED ABOVE, BE LIABLE TO YOU
FOR DAMAGES, INCLUDING ANY GENERAL, SPECIAL, INCIDENTAL OR
CONSEQUENTIAL DAMAGES ARISING OUT OF THE USE OR INABILITY TO USE THE
LIBRARY (INCLUDING BUT NOT LIMITED TO LOSS OF DATA OR DATA BEING
RENDERED INACCURATE OR LOSSES SUSTAINED BY YOU OR THIRD PARTIES OR A
FAILURE OF THE LIBRARY TO OPERATE WITH ANY OTHER SOFTWARE), EVEN IF
SUCH HOLDER OR OTHER PARTY HAS BEEN ADVISED OF THE POSSIBILITY OF SUCH
DAMAGES.

                     END OF TERMS AND CONDITIONS

           How to Apply These Terms to Your New Libraries

  If you develop a new library, and you want it to be of the greatest
possible use to the public, we recommend making it free software that
everyone can redistribute and change.  You can do so by permitting
redistribution under these terms (or, alternatively, under the terms of the
ordinary General Public License).

  To apply these terms, attach the following notices to the library.  It is
safest to attach them to the start of each source file to most effectively
convey the exclusion of warranty; and each file should have at least the
"copyright" line and a pointer to where the full notice is found.

    <one line to give the library's name and a brief idea of what it does.>
    Copyright (C) <year>  <name of author>

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA

Also add information on how to contact you by electronic and paper mail.

You should also get your employer (if you work as a programmer) or your
school, if any, to sign a "copyright disclaimer" for the library, if
necessary.  Here is a sample; alter the names:

  Yoyodyne, Inc., hereby disclaims all copyright interest in the
  library `Frob' (a library for tweaking knobs) written by James Random Hacker.

  <signature of Ty Coon>, 1 April 1990
  Ty Coon, President of Vice

That's all there is to it!
```

## nv-codec-headers n12.1.14.0 (MIT)

FFmpeg's copy of NVIDIA's Video Codec SDK headers (https://github.com/FFmpeg/nv-codec-headers, tag n12.1.14.0), used
only to build `avcodec-61.dll`'s h264_nvenc encoder. Each header carries its own notice: "Copyright (c) 2010-2023
NVIDIA Corporation" (nvEncodeAPI.h) and "Copyright (c) 2016" (the dynamic loaders), under the MIT licence:

```
Permission is hereby granted, free of charge, to any person
obtaining a copy of this software and associated documentation
files (the "Software"), to deal in the Software without
restriction, including without limitation the rights to use,
copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the software, and to permit persons to whom the
software is furnished to do so, subject to the following
conditions:

The above copyright notice and this permission notice shall be
included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
OTHER DEALINGS IN THE SOFTWARE.
```

## quickjs-ng v0.17.0 MIT license

Source: https://github.com/quickjs-ng/quickjs/tree/v0.17.0

```
The MIT License (MIT)

Copyright (c) 2017-2026 Fabrice Bellard
Copyright (c) 2017-2024 Charlie Gordon
Copyright (c) 2023-2026 Ben Noordhuis
Copyright (c) 2023-2026 Saúl Ibarra Corretgé

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## AMD FSR SDK 2.4.0 (Advanced Micro Devices)

Source: https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/v2.4.0 - the C API's headers (MIT, the notice
in each file):

```
Copyright (C) 2026 Advanced Micro Devices, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files(the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions :

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

The signed DLLs (`amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll`, `amd_fidelityfx_framegeneration_vk.dll`) are under the SDK's
`Kits/FidelityFX/docs/license.md`, which the build copies next to them; in short: "Copyright (C) Advanced Micro
Devices, Inc. All rights reserved. REDISTRIBUTION: Permission is hereby granted, free of charge, to any person obtaining
a copy of this software ... to install, reproduce, copy and distribute copies of the Software, in binary form only ...
provided that ... No reverse engineering, decompilation, or disassembly of this Software is permitted. Redistributions
must reproduce the above copyright notice, this permission notice, and the following disclaimers and notices in the
Software documentation and/or other materials provided with the Software." followed by its disclaimers of warranty and
limitation of liability (the full text in that file).

## NVIDIA Streamline 2.14.16 (NVIDIA Corporation) (MIT)

Source: https://github.com/NVIDIA-RTX/Streamline/tree/v2.14.16

```
Copyright (c) 2023 NVIDIA CORPORATION. All rights reserved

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

## NVIDIA DLSS (NGX) - nvngx_dlss.dll, nvngx_dlssd.dll, nvngx_dlssg.dll

Distributed under the NVIDIA RTX SDKs licence, whose full text is `nvngx_dlss.license.txt` in the Streamline release
(the build copies it next to the DLLs). This application uses NVIDIA DLSS (Super Resolution, Ray Reconstruction and
Frame Generation). NVIDIA, RTX and DLSS are trademarks of NVIDIA Corporation.

## NVIDIA Reflex - NvLowLatencyVk.dll

Distributed under NVIDIA's SDK licence with its Reflex Low Latency SDK supplement, whose full text is `reflex.license.txt`
in the Streamline release (the build copies it next to the DLL). This application uses NVIDIA Reflex. NVIDIA and Reflex
are trademarks of NVIDIA Corporation.

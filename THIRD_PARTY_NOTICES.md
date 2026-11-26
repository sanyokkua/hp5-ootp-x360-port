# Third-party notices

Harry Potter and the Order of the Phoenix for Mac is free software under the GNU General Public License, version 3 or
(at your option) any later version (GPL-3.0-or-later; [`COPYING`](COPYING), [`NOTICE`](NOTICE)). It is built on the
SpeedBreaker runtime and on the software by others listed here, under their own licenses. The license texts are in
[`LICENSES/`](LICENSES); the installer carries them in `Contents/Resources/kit/licenses/` and the installed app in
`Harry Potter and the Order of the Phoenix.app/Contents/Resources/licenses`.

## The runtime and the recompiler

| Project | What it does here | License | Text |
|---|---|---|---|
| **SpeedBreaker**: Copyright (C) 2026 project(u) and SpeedBreaker contributors | The whole runtime (`runtime/`): kernel and XAM, the Xenos GPU on Vulkan, audio, input, the settings menu, crash, hang and bug reports. From SpeedBreaker: Carbon v0.1.3 by way of the NFS: ProStreet and Undercover ports ([`docs/upstream-patches/`](docs/upstream-patches/README.md)). | GPL-3.0-or-later | [`COPYING`](COPYING), [`LICENSES/GPL-3.0.txt`](LICENSES/GPL-3.0.txt) |
| **Unleashed Recompiled**: hedge-dev and contributors | Parts of the kernel, XAM, memory, heap and threading code are adapted from it (each such file says so at the top). | GPL-3.0-or-later | [`LICENSES/GPL-3.0.txt`](LICENSES/GPL-3.0.txt) |
| **Xenia**: Copyright Ben Vanik and Xenia contributors | The Xenos GPU register, microcode and format headers are ported from it (`runtime/gpu/xenos/`), as is the NT status table (`runtime/kernel/imports_error.cpp`). Its kernel, XMA and GPU behaviour is the reference throughout. | BSD-3-Clause | [`LICENSES/Xenia-BSD-3-Clause.txt`](LICENSES/Xenia-BSD-3-Clause.txt) |
| **freedreno**: Copyright (c) 2012 Rob Clark | Shader instruction formats, through Xenia's `ucode.h`. | MIT | [`LICENSES/freedreno-MIT.txt`](LICENSES/freedreno-MIT.txt) |
| **XenonRecomp** (with XenonUtils): Copyright (c) 2025 hedge-dev and contributors | Translates the game's PowerPC code into C++ (with the patches in `patches/xenonrecomp/`, vendored in `thirdparty/XenonRecomp`); the installer kit carries its program, and its XEX loader is compiled into the runtime. | MIT | [`LICENSES/XenonRecomp-MIT.md`](LICENSES/XenonRecomp-MIT.md) |
| **libmspack**: (C) 2003-2023 Stuart Caie | LZX decompression of the XEX (`lzxd.c`, through XenonRecomp), in the runtime and in XenonRecomp. | LGPL-2.1 | [`LICENSES/libmspack-LGPL-2.1.txt`](LICENSES/libmspack-LGPL-2.1.txt) |
| **tiny-AES-c** | XEX decryption (through XenonRecomp). | Unlicense | [`LICENSES/tiny-AES-c-Unlicense.txt`](LICENSES/tiny-AES-c-Unlicense.txt) |
| **TinySHA1**: Copyright (c) 2012-22 Saurav Mohapatra | SHA-1, in XenonRecomp's XEX patcher. | ISC-style | [`LICENSES/TinySHA1-ISC.txt`](LICENSES/TinySHA1-ISC.txt) |
| **toml++**: Copyright (c) Mark Gillard | Reads and writes `settings.toml`, and XenonRecomp's configuration. | MIT | [`LICENSES/tomlplusplus-MIT.txt`](LICENSES/tomlplusplus-MIT.txt) |
| **SIMDe**: Copyright (c) 2017 Evan Nemerson and contributors | Vector instructions in the translated code (through XenonRecomp; the kit carries its headers). | MIT | [`LICENSES/SIMDe-MIT.txt`](LICENSES/SIMDe-MIT.txt) |
| **{fmt}**: Copyright (c) 2012 - present, Victor Zverovich and {fmt} contributors | XenonRecomp's text output. | MIT | [`LICENSES/fmt-MIT.txt`](LICENSES/fmt-MIT.txt) |
| **xxHash**: Copyright (c) 2012-2021 Yann Collet | Hashes in XenonRecomp. | BSD-2-Clause | [`LICENSES/xxHash-BSD-2-Clause.txt`](LICENSES/xxHash-BSD-2-Clause.txt) |
| **GNU binutils' PowerPC disassembler** (`ppc-dis.c`): Copyright Free Software Foundation, Inc. | Decodes the game's instructions in XenonRecomp (`thirdparty/XenonRecomp/thirdparty/disasm`). | GPL-2.0-or-later (used under GPL-3.0) | [`LICENSES/GPL-3.0.txt`](LICENSES/GPL-3.0.txt) |

## Compiled into the game

| Project | What it does here | License | Text |
|---|---|---|---|
| **Dear ImGui** 1.92.9: Copyright (c) 2014-2026 Omar Cornut | The settings menu and the overlays (`runtime/thirdparty/imgui`). | MIT | [`LICENSES/DearImGui-MIT.txt`](LICENSES/DearImGui-MIT.txt) |
| **stb_truetype, stb_rect_pack, stb_textedit**: Copyright (c) 2017 Sean Barrett | Font rasterising and text editing, inside Dear ImGui. | MIT (or public domain) | [`LICENSES/stb-MIT.txt`](LICENSES/stb-MIT.txt) |
| **Roboto** (Medium): Copyright 2011 Google Inc. | The menus' font, embedded in the program. Roboto is a trademark of Google. | Apache-2.0 | [`LICENSES/Apache-2.0.txt`](LICENSES/Apache-2.0.txt) |
| **o1heap**: Copyright (c) 2020 Pavel Kirienko | The game's heap allocator (`runtime/thirdparty/o1heap`). | MIT | [`LICENSES/o1heap-MIT.txt`](LICENSES/o1heap-MIT.txt) |
| **QR Code generator library** (C) 1.8.0: Copyright (c) 2022 Project Nayuki | The runtime's update dialog (`runtime/thirdparty/qrcodegen`; Check for Updates is hidden in this port). | MIT | [`LICENSES/qrcodegen-MIT.txt`](LICENSES/qrcodegen-MIT.txt) |
| **AMD FidelityFX Super Resolution 1** (FSR 1, `ffx_a.h` and `ffx_fsr1.h` at commit a21ffb8): Copyright (c) 2021 Advanced Micro Devices, Inc. | Settings > Graphics > Upscaling's FSR 1 (`runtime/thirdparty/fsr1`, unmodified). | MIT | [`LICENSES/FidelityFX-FSR-MIT.txt`](LICENSES/FidelityFX-FSR-MIT.txt) |
| **FFmpeg** 7.1.1: the FFmpeg developers | The XMA1, XMA2 and WMA Pro audio decoders, as static libraries in the installer kit, linked into the game on the player's Mac (so they can be relinked). Built without any GPL parts, with one SpeedBreaker change: [`patches/ffmpeg/0001-xma-single-stream-no-holdback.patch`](patches/ffmpeg/0001-xma-single-stream-no-holdback.patch). Source: `https://ffmpeg.org/releases/ffmpeg-7.1.1.tar.xz` plus that patch; [`scripts/build_ffmpeg_xma.sh`](scripts/build_ffmpeg_xma.sh) builds it. | LGPL-2.1-or-later | [`LICENSES/FFmpeg-LGPL-2.1.txt`](LICENSES/FFmpeg-LGPL-2.1.txt) |

## Libraries in the app

Built from their projects' own source releases by [`scripts/macos/build_deps.sh`](scripts/macos/build_deps.sh) for macOS
15 (all but MoltenVK, which is Homebrew's 1.4.2); the app's `Contents/Resources/licenses/README.txt` names the version,
source archive and SHA-256 of each, next to its license files.

| Project | What it does here | License | Text |
|---|---|---|---|
| **SDL3** 3.4.16: Copyright (C) 1997-2026 Sam Lantinga | Window, input, controllers, audio. It includes HIDAPI (Copyright (c) 2010 Alan Ott, Signal 11 Software; under its BSD-style license) and yuv2rgb (Copyright (c) 2016 Adrien Descamps). | zlib; HIDAPI and yuv2rgb: BSD-3-Clause | [`LICENSES/SDL3-Zlib.txt`](LICENSES/SDL3-Zlib.txt); [`LICENSES/HIDAPI-BSD-3-Clause.txt`](LICENSES/HIDAPI-BSD-3-Clause.txt); [`LICENSES/yuv2rgb-BSD-3-Clause.txt`](LICENSES/yuv2rgb-BSD-3-Clause.txt) |
| **glslang** 16.6.0: The Khronos Group Inc. and others | Compiles the game's shaders while it runs. | BSD-3-Clause and others (its own list) | [`LICENSES/glslang.txt`](LICENSES/glslang.txt) |
| **SPIRV-Tools** (Vulkan SDK 1.4.357.0): The Khronos Group Inc. and others | Used by glslang. | Apache-2.0 | [`LICENSES/Apache-2.0.txt`](LICENSES/Apache-2.0.txt) |
| **MoltenVK** 1.4.2 (with SPIRV-Cross): Copyright (c) 2015-2026 The Brenwill Workshop Ltd., The Khronos Group Inc. | Vulkan on Apple's Metal. It includes cereal (Copyright (c) 2013-2022 Randolph Voorhies, Shane Grant; BSD-3-Clause). | Apache-2.0; cereal: BSD-3-Clause | [`LICENSES/Apache-2.0.txt`](LICENSES/Apache-2.0.txt); [`LICENSES/cereal-BSD-3-Clause.txt`](LICENSES/cereal-BSD-3-Clause.txt) |
| **Vulkan Loader** (Vulkan SDK 1.4.357.0): The Khronos Group Inc., Valve Corporation, LunarG, Inc. | Loads MoltenVK. It includes cJSON (Copyright (c) 2009-2017 Dave Gamble and cJSON contributors). | Apache-2.0; cJSON: MIT | [`LICENSES/Apache-2.0.txt`](LICENSES/Apache-2.0.txt); [`LICENSES/cJSON-MIT.txt`](LICENSES/cJSON-MIT.txt) |
| **Vulkan-Headers** and **SPIRV-Headers**: The Khronos Group Inc. | Headers the game, the Vulkan Loader, glslang and SPIRV-Tools are built with. | Apache-2.0 or MIT (Vulkan-Headers); MIT (SPIRV-Headers) | [`LICENSES/Apache-2.0.txt`](LICENSES/Apache-2.0.txt) or [`LICENSES/Vulkan-Headers-MIT.txt`](LICENSES/Vulkan-Headers-MIT.txt); [`LICENSES/SPIRV-Headers.txt`](LICENSES/SPIRV-Headers.txt) |

## The installer

The DMG's installer builds the game on the player's Mac from their own disc: its kit carries XenonRecomp's program, the
runtime as compiled objects, FFmpeg-XMA's static libraries and the app's libraries (all above), and this project's
scripts (`installer/`, `mac/`). The installer model and its kit, build, import and icon scripts adapt those of the
series' ports, which come from **NFSU2Deadware** by LeoDeadware (Copyright (c) 2026 LeoDeadware; MIT,
[`LICENSES/MIT-NFSU2Deadware.txt`](LICENSES/MIT-NFSU2Deadware.txt)).

## Source code of the LGPL parts

FFmpeg and libmspack (LGPL-2.1) are linked into the game on the player's Mac. Their complete source code, at the versions
in the downloads, is published next to the downloads of each release on the project's
[Releases](https://github.com/sanyokkua/hp5-ootp-x360-port/releases) page, as
`Harry-Potter-Order-of-the-Phoenix-<version>-third-party-source.tar.xz` ([`tools/make_source_archive.sh`](tools/make_source_archive.sh)):

- FFmpeg 7.1.1 as released (`ffmpeg-7.1.1.tar.xz`), SpeedBreaker's patch and the build script with its configure
  options;
- libmspack, as XenonRecomp carries it.

If it is ever missing, ask through the project's [issue tracker](https://github.com/sanyokkua/hp5-ootp-x360-port/issues):
for at least three years after a release, a copy is provided at no charge.

## Tools used to build it, not shipped

- **extract-xiso** (`thirdparty/extract-xiso`, vendored, 2.7.1): Copyright (c) 2003 in, maintained by XboxDev; BSD-style
  ([`LICENSES/extract-xiso-BSD.txt`](LICENSES/extract-xiso-BSD.txt)). For developers unpacking their own disc image;
  the installer reads the disc image with its own `mac/xiso.py`.
- **Xenia's PowerPC instruction tests**: the recompiler's instruction tests (`tests/`), downloaded by
  `scripts/setup_tools.sh` for developers.
- **The Simpsons Game recomp** by steph2cx (https://github.com/steph2cx/simpsons-recomp): read as a reference for an EA
  2007 game on XenonRecomp; no code taken.

## Thanks

project(u) and the SpeedBreaker contributors, for the runtime this port stands on; the hedge-dev team, for XenonRecomp and
the approach of Unleashed Recompiled that SpeedBreaker follows; and the Xenia project, for years of Xbox 360 research.

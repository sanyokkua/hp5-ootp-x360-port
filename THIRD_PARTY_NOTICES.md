# Third-party notices

Harry Potter and the Order of the Phoenix for Mac (MIT, `LICENSE`) is built on the work below. The installer ships each one's license text in
`Contents/Resources/kit/licenses/`. One license text per dependency is in `LICENSES/` (see `LICENSES/README.md`).

| Project | What it gives | Where | License |
|---|---|---|---|
| [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) by hedge-dev and contributors, with our changes | the recompiler: the game's program as C++; its header is compiled with that | `tools/recomp/xenonrecomp`; built on the player's Mac | MIT (`LICENSES/MIT-XenonRecomp.txt`) |
| [Xenia](https://github.com/xenia-canary/xenia-canary) by Ben Vanik and contributors | reads and patches the player's program, and the names of the console's functions, inside the recompiler; no part of the game | `tools/recomp/xenonrecomp/XenonUtils/xex_patcher.cpp`, `tools/recomp/xenonrecomp/XenonUtils/xbox` | BSD-3-Clause (`LICENSES/BSD-xenia.txt`) |
| GNU binutils' PowerPC disassembler | reads the program's code, inside the recompiler; no part of the game | `tools/recomp/xenonrecomp/thirdparty/disasm` | GPL-2.0-or-later (`LICENSES/GPL-3.0.txt`) |
| [libmspack](https://www.cabextract.org.uk/libmspack/) by Stuart Caie, `lzxd.c` | unpacks default.xex, inside the recompiler; no part of the game | `tools/recomp/xenonrecomp/thirdparty/libmspack` | LGPL-2.1 (`LICENSES/LGPL-2.1.txt`) |
| [FFmpeg](https://ffmpeg.org) 9.0.3, the files of its XMA decoder, with our patch | decodes XMA sound; this game has none | `third_party/ffmpeg`; `libxma.dylib` in the app | LGPL-2.1-or-later (`LICENSES/LGPL-2.1.txt`) |
| [simde](https://github.com/simd-everywhere/simde) | vector instructions of the translated program | `tools/recomp/xenonrecomp/thirdparty/simde` | MIT (`COPYING` there) |
| [{fmt}](https://github.com/fmtlib/fmt), [toml++](https://github.com/marzer/tomlplusplus), [xxHash](https://github.com/Cyan4973/xxHash), [tiny-AES-c](https://github.com/kokke/tiny-AES-c), [TinySHA1](https://github.com/mohaps/TinySHA1) | parts of the recompiler; not in the game | `tools/recomp/xenonrecomp/thirdparty` | MIT, MIT, BSD-2-Clause, Unlicense, ISC (their texts are there) |
| [Dear ImGui](https://github.com/ocornut/imgui) 1.92.9 by Omar Cornut | the overlay's drawing layer: draw list, font atlas, Metal backend. It holds [stb](https://github.com/nothings/stb) by Sean Barrett and the Proggy fonts by Tristan Grimmer and Disco Hello (MIT) | `overlay/third_party/imgui` | MIT (`LICENSES/MIT-imgui.txt`, `LICENSES/MIT-stb.txt`, `LICENSES/MIT-proggy.txt`) |
| [Roboto](https://fonts.google.com/specimen/Roboto) Medium, the copy shipped in Dear ImGui's [`misc/fonts`](https://github.com/ocornut/imgui/tree/master/misc/fonts) (byte-identical) | the settings menu's font, compiled in | `overlay/fonts` | Apache-2.0 (`LICENSES/Apache-2.0-Roboto.txt`) |
| [SDL3](https://github.com/libsdl-org/SDL) 3.4.16 | window, input, gamepads, sound | `tools/build_deps.sh` builds it; `libSDL3.0.dylib` in the app | Zlib (`licenses/SDL3/LICENSE.txt` in the installer's kit) |

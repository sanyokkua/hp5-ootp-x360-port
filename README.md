# Harry Potter Order of the Phoenix for Mac

*Harry Potter and the Order of the Phoenix* (EA UK / Electronic Arts, 2007), the Xbox 360 version, being ported to run
natively on Apple Silicon Macs.

**Status: in development (0.0.1, unreleased).** The runtime builds; the game does not boot yet. There is no download.

## What it is

The game's own program, translated from the Xbox 360's PowerPC code into C++ (static recompilation with
[XenonRecomp](https://github.com/hedge-dev/XenonRecomp)) and compiled for your Mac. It is not an emulator: a runtime stands
in for the console (kernel and XAM calls, the Xenos GPU through SPIR-V and MoltenVK, XMA audio through FFmpeg, input
through SDL3) with a settings overlay over the game (F1, Cmd+, or Back + Start).

Almost everything here is other people's work:

- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) by **hedge-dev** (Skyth and contributors) translates Xbox 360
  code to C++.
- **SpeedBreaker** (NFS: Most Wanted, and SpeedBreaker: Carbon) by project(u) and the SpeedBreaker contributors is the
  runtime this port runs on, by way of the [NFS: ProStreet](https://github.com/sanyokkua/speedbreaker-prostreet) and
  [NFS: Undercover](https://github.com/sanyokkua/speedbreaker-undercover) ports.
- [Xenia](https://github.com/xenia-project/xenia) is the reference for the GPU and the kernel.
- The credits and licences of everything bundled are in [NOTICE](NOTICE), [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)
  and [LICENSES/](LICENSES).

How it is being made: [docs/PORTING.md](docs/PORTING.md). Changes per version: [CHANGELOG.md](CHANGELOG.md).

## No game files

This repository has no game code or data, and never will. You need your own disc image of the **USA Xbox 360 release**
(title 45410819, `default.xex` SHA-256 `9c59b114c4a7603050e0c7ae5d2a70965245ca8f50bb3814e330216f4fb88b00`). The recompiled
code (`ppc-hp5/`) is generated from your own `default.xex` and is never committed.

## Build from source

Apple Silicon, macOS 15 or newer, Xcode's Command Line Tools and Homebrew.

```sh
brew install cmake ninja llvm sdl3 glslang molten-vk vulkan-loader vulkan-headers
scripts/setup_tools.sh                      # XenonRecomp (patched) and FFmpeg-XMA into tools/
# Extract your disc into game-hp5/files (data*.big, default.xex, movies*.big, music.big), then:
mkdir -p ppc-hp5
tools/XenonRecomp/build/XenonRecomp/XenonRecomp config/hp5/hp5.toml tools/XenonRecomp/XenonUtils/ppc_context.h
cmake -S . -B build/hp5 -G Ninja -DCMAKE_BUILD_TYPE=Release -DSB_GAME=hp5 -DSB_TESTS=ON \
  -DCMAKE_C_COMPILER=/opt/homebrew/opt/llvm/bin/clang -DCMAKE_CXX_COMPILER=/opt/homebrew/opt/llvm/bin/clang++
cmake --build build/hp5
ctest --test-dir build/hp5 -j8
NFSMW_GAME_DIR=$PWD/game-hp5/files build/hp5/runtime/SpeedBreaker
```

The game's files, saves, settings and logs go in `~/Library/Application Support/Harry Potter and the Order of the Phoenix/`.

## Legal

GPL-3.0-or-later (see [COPYING](COPYING)), keeping the upstream projects' credits and licences. This is an unofficial fan
project, not affiliated with or endorsed by Warner Bros. Entertainment, Electronic Arts or Microsoft. *Harry Potter* and
related names are trademarks of Warner Bros. Entertainment Inc.; Xbox 360 is a trademark of Microsoft. No game files are
included or distributed.

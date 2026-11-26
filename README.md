# Harry Potter Order of the Phoenix for Mac

*Harry Potter and the Order of the Phoenix* (EA UK / Electronic Arts, 2007), the Xbox 360 version, being ported to run
natively on Apple Silicon Macs.

**Status: in development (0.0.1, unreleased).** Plays from a new game through Little Whinging and Grimmauld Place; Hogwarts is being checked. There is no download yet.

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

## Install and play

You need an **Apple Silicon Mac with macOS 15 or newer**, about **7 GB of free disk space** and your own disc image (ISO)
of the **USA Xbox 360 release** of *Harry Potter and the Order of the Phoenix*. Nothing of the game is included: the
installer builds it on your Mac from your disc.

1. Download `Harry-Potter-Order-of-the-Phoenix-<version>.dmg` (no release yet: `tools/make_dmg.sh` makes it), open it
   and drag **Harry Potter and the Order of the Phoenix Installer** to Applications.
2. **Open it.** The installer isn't notarized by Apple, so the first time macOS refuses. Close that message (don't move
   it to the Trash), go to **System Settings > Privacy & Security**, scroll to the message about it, click
   **Open Anyway** and confirm.
3. **Apple's Command Line Tools.** The game is compiled with them. If they aren't installed, macOS offers to install
   them: click Install, and the installer goes on by itself when they are there.
4. **Choose your disc image.** The installer copies the game's files (about 4.6 GB) into
   `~/Library/Application Support/Harry Potter and the Order of the Phoenix/game`, checking every file against the USA
   disc's SHA-256, translates the game's program to C++ with XenonRecomp, checks the result against the tested one and
   compiles it. On an M1 Pro that took about a minute, once. A window shows how far it is.
5. **Harry Potter and the Order of the Phoenix** is put in Applications (in `~/Applications` when Applications isn't
   writable) and opens. Play it from there. You can delete the disc image and the installer afterwards; opening the
   installer again offers Play or Rebuild.

The installer's log is `~/Library/Application Support/Harry Potter and the Order of the Phoenix/logs/install.log`.

## Build from source

Apple Silicon, macOS 15 or newer, Xcode's Command Line Tools and Homebrew.

```sh
brew install cmake ninja llvm sdl3 glslang molten-vk vulkan-loader vulkan-headers
scripts/setup_tools.sh                      # XenonRecomp (thirdparty/, patched) and FFmpeg-XMA into tools/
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

The players' DMG (installer + kit, no game code): `scripts/macos/build_deps.sh build/deps` once (the app's libraries
for macOS 15), then `tools/make_dmg.sh` (it builds `build/kit` with Apple's clang, runs `tools/kit.py` and
`tests/dmg_no_game_code.sh`). Before publishing: `tools/publish_check.sh`. How the kit works: [docs/PORTING.md](docs/PORTING.md),
"Release kit".

## Legal

GPL-3.0-or-later (see [COPYING](COPYING)), keeping the upstream projects' credits and licences. This is an unofficial fan
project, not affiliated with or endorsed by Warner Bros. Entertainment, Electronic Arts or Microsoft. *Harry Potter* and
related names are trademarks of Warner Bros. Entertainment Inc.; Xbox 360 is a trademark of Microsoft. No game files are
included or distributed.

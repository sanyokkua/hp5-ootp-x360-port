# Harry Potter Order of the Phoenix for Mac

*Harry Potter and the Order of the Phoenix* (EA UK / Electronic Arts, 2007), the Xbox 360 version, ported to run natively
on Apple Silicon Macs.

**Version 0.1.0.** Plays from a new game through the logos and movies, Little Whinging, the dementors and the Patronus
lesson, Grimmauld Place and into Hogwarts (the courtyard and the Gryffindor common room), with saving and Continue. It
runs at the game's own 30 fps or at 60 fps in levels, at up to 3x the console's resolution, with the game's own movies,
music and speech. The first Harry Potter port of this series from the Xbox 360, and the first on the SpeedBreaker
runtime to install the series' way: the installer builds the game on your Mac from your own disc.

<p align="center">
  <img src="docs/screenshots/main-menu.webp" width="49%" alt="The main menu">
  <img src="docs/screenshots/hogwarts.webp" width="49%" alt="Hogwarts: the Gryffindor common room">
</p>

## What it is

The game's own program, translated from the Xbox 360's PowerPC code into C++ and compiled for your Mac. It is not an
emulator: there is no virtual Xbox 360, the game runs as a normal Mac app, with the disc's own levels, voices, music,
cutscenes and movies. A runtime stands in for the console (its kernel, the Xenos graphics chip through Vulkan on Metal,
audio, controllers), with a settings menu over the game.

Almost everything here is other people's work, and this is their port as much as ours:

- **SpeedBreaker** by **project(u)** and the SpeedBreaker contributors
  ([SpeedBreaker: Carbon](https://github.com/SpeedBreakerProject/speedbreaker-carbon), NFS: Most Wanted) is the runtime
  this port runs on: the kernel, the Xenos GPU translated to SPIR-V on MoltenVK, XMA audio, input, the settings menu,
  the crash and bug reports. It came here by way of our [NFS: ProStreet](https://github.com/sanyokkua/speedbreaker-prostreet)
  and [NFS: Undercover](https://github.com/sanyokkua/speedbreaker-undercover) ports.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) by **hedge-dev** (Skyth and contributors) translates Xbox 360
  code to C++; parts of the runtime are adapted from hedge-dev's
  [Unleashed Recompiled](https://github.com/hedge-dev/UnleashedRecomp).
- [Xenia](https://github.com/xenia-project/xenia) is the reference for the GPU and the kernel; its GPU headers are in the
  runtime.
- [The Simpsons Game recomp](https://github.com/steph2cx/simpsons-recomp) by **steph2cx** (another EA game of 2007 on
  XenonRecomp, on Apple Silicon) was read for the traps to expect.
- The installer and its kit follow the series' ports ([Goblet of Fire](https://github.com/sanyokkua/hp4-gof-xbox-port),
  [NFS Underground 2](https://github.com/sanyokkua/nfsu2-xbox-port)), whose model comes from LeoDeadware's
  [NFSU2Deadware](https://github.com/LeoDeadware/NFSU2Deadware).

- It is an experiment, worked on when time allows; it is **not actively supported**.
- Apple Silicon and **macOS 15 or newer** only, and only the **Xbox 360 USA disc**.

How it was made, step by step: [docs/PORTING.md](docs/PORTING.md). Changes per version: [CHANGELOG.md](CHANGELOG.md).

## Install and play

You need:
- an **Apple Silicon Mac** (M1 or newer) with **macOS 15 or newer**;
- **Apple's Command Line Tools** (the installer offers to install them);
- about **7 GB of free disk space** (4.6 GB for the game's files, the rest while it is built);
- your own disc image (ISO) of the **USA Xbox 360 release** of *Harry Potter and the Order of the Phoenix* (title
  45410819). Nothing of the game is included: the installer builds it on your Mac from your disc.

1. Download `Harry-Potter-Order-of-the-Phoenix-<version>.dmg` from
   [Releases](https://github.com/sanyokkua/hp5-ootp-x360-port/releases), open it and drag
   **Harry Potter and the Order of the Phoenix Installer** to Applications.
2. **Open it.** The installer isn't notarized by Apple, so the first time macOS refuses. Close that message (don't move
   it to the Trash), go to **System Settings > Privacy & Security**, scroll to the message about it, click
   **Open Anyway** and confirm.
3. **Apple's Command Line Tools.** The game is compiled with them. If they aren't installed, macOS offers to install
   them: click Install, and the installer goes on by itself when they are there.
4. **Choose your disc image.** The installer copies the game's files (4.6 GB) into
   `~/Library/Application Support/Harry Potter and the Order of the Phoenix/game`, checking every file against the USA
   disc's SHA-256, translates the game's program to C++ with XenonRecomp, checks the result against the tested one and
   compiles it. On an M1 Pro that takes about a minute, once. A window shows how far it is.
5. **Harry Potter and the Order of the Phoenix** is put in Applications (in `~/Applications` when Applications isn't
   writable) and opens. Play it from there. You can delete the disc image and the installer afterwards; opening the
   installer again offers Play or Rebuild.

The app's icon is made from the game's own title image on your disc, like the other ports' icons.

### Controls

**A controller** works as on the Xbox 360: anything macOS knows (Xbox, PlayStation, MFi). Connect it before or while the
game runs. Spells, the wand and the Patronus use the **right stick**, as on the console.

**The keyboard** works as a controller at the same time. The defaults (Settings > Controls changes them, two keys for
each control):

| Key | Xbox 360 controller |
|---|---|
| A / D, Left / Right arrows | left stick left / right (walking); the arrows are the D-pad too |
| Up / Down arrows | left stick up / down, and the D-pad up / down |
| O / L / K / ; | right stick up / down / left / right (the wand) |
| Space | A |
| Backspace | B |
| Left Shift | X |
| Left Control | Y |
| Q / E | LB / RB |
| W / S | right / left trigger |
| Return | Start |
| Esc | Back |
| Z / C | left / right stick click |

### The settings menu

| | Controller | Keyboard and mouse |
|---|---|---|
| Open and close | **Back + Start** together | **F1** (on a MacBook **fn+F1**, unless the F-keys are set as standard keys) or **Cmd+,** |
| Choose a setting | D-pad or left stick up/down | arrows up/down, or the mouse |
| Change it | D-pad or left stick left/right, **A** | arrows left/right, Return, or click the arrows |
| Change page | **LB / RB** | Q / E |
| Close | **B** | Esc |

While the menu is open the game gets no input. Under the list, the chosen setting says what it does; every setting
applies at once. At the bottom: **Reset page**, **Close** and **Quit Game**.

| Page | Setting | Choices (default in bold) | What it does |
|---|---|---|---|
| Display | Fullscreen | On, **Off** | the whole screen without a window frame; the picture keeps its 16:9 shape |
| | V-Sync | **On**, Off | each picture waits for the display's refresh (no tearing) |
| | Frame Rate | Auto, **60 fps**, 30 fps | the most frames a second: 30 for less heat and power; Auto drops to 30 when the Mac is hot |
| | Gameplay Frame Rate | **30 fps (original)**, 60 fps | the rate in levels, in-engine cutscenes and the main menu; the game keeps its speed at 60. Needs Frame Rate 60 |
| | Brightness | -5 to +5, **0** | lighter or darker shadows and mid-tones |
| | Xbox 360 Display Gamma | **On**, Off | the gamma ramp the game sets for the console's TV output |
| | HDR Output | On, **Off** | only on an HDR (EDR) screen such as a MacBook Pro's: highlights above normal white |
| | HDR Strength | **2x**, 3x, 4x | how bright HDR highlights get |
| Graphics | Anti-Aliasing | **On**, Off | an FXAA-style pass over the finished picture |
| | Upscaling | **Bicubic**, Bilinear, FSR 1 | how the picture is resized to the window |
| | Sharpening | 0 to 1, **0.3** | extra sharpness after resizing |
| | Anisotropic Filtering | **Auto** (4x on a Mac's built-in GPU), Off, 2x, 4x, 8x, 16x | floors and walls at an angle stay sharp |
| | Mipmaps | **On**, Off | the game's smaller textures in the distance (no shimmer) |
| | Internal Resolution | **Auto** (up to 2x on a built-in GPU), 1x (720p), 1.5x, 2x, 3x (2160p) | how many pixels the game draws |
| Audio | Master Volume | 0-100%, **100%** | all the game's sound, before the Mac's volume |
| | Mute | On, **Off** | silences the game |
| | Mute in Background | On, **Off** | silences the game while another app is in front |
| Input | Stick Deadzone | **8%** | how far a stick moves before the game sees it |
| | Trigger Deadzone | **2%** | how far a trigger is pressed before the game sees it |
| | Vibration | **On**, Off | controller rumble when the game asks for it |
| Controls | 24 rows | the keys above | two keys for each Xbox 360 control |
| Advanced | Performance Overlay | On, **Off** | frames a second, frame, CPU and GPU time, top left |
| | Save Bug Report | | a zip on the Desktop: recent logs, crash and hang reports, settings, a system summary and a screenshot |

The game's own **Options** (on its main and pause menus) are there as on the console.

### Saving and quitting

The game saves the way it always did: it asks to turn on autosave at the start of a new game and saves at checkpoints;
**Continue** on the main menu loads the last save. To quit, use **Quit Game** in the settings menu (it asks first),
**Cmd+Q**, or close the window. Progress since the last save is lost, as when an Xbox 360 is switched off.

### Your files

| Folder | What |
|---|---|
| `~/Library/Application Support/Harry Potter and the Order of the Phoenix/game/` | the disc's files (4.6 GB) |
| `.../save/` | the game's saves (the console's save device) |
| `.../settings.toml` | the settings menu's choices |
| `.../logs/` | the game's logs (one per run, the last few), crash and hang reports, and `install.log` |
| `.../build/` | the installer's work folder |
| `~/Library/Caches/Harry Potter and the Order of the Phoenix/` | translated shaders, made while you play |

To remove the game, delete **Harry Potter and the Order of the Phoenix** from Applications and these two folders.

### Known limits

- The later chapters (the lessons, Dumbledore's Army, the Ministry of Magic) haven't been played through yet.
- Vibration is passed to the controller, but no scene tested so far used it.
- HDR was tried only on a MacBook Pro's built-in XDR screen; Fullscreen was checked on that screen only.
- At 60 fps, lip sync, duels and the camera in every place aren't checked yet (the game keeps its speed; measured in
  the tutorial and at Grimmauld Place).

## Screenshots

<p align="center">
  <img src="docs/screenshots/cutscene.webp" width="49%" alt="The opening cutscene in Little Whinging">
  <img src="docs/screenshots/little-whinging.webp" width="49%" alt="Little Whinging: the dementors in the underpass">
  <img src="docs/screenshots/grimmauld-place.webp" width="49%" alt="Grimmauld Place: the Black family tapestry">
  <img src="docs/screenshots/settings.webp" width="49%" alt="The settings menu over the game">
</p>

## How it works

The Xbox 360 runs the game's program, `default.xex` (PowerPC code, encrypted and compressed on the disc), on a
three-core IBM CPU with Microsoft's kernel and ATI's Xenos graphics chip. A Mac has none of these, so:

- **The program is translated once.** XenonRecomp reads `default.xex`, finds its functions and writes each as a C++
  function (about 150 MB of C++ in 170 files). Apple's compiler turns that into ARM code for your Mac. This happens on
  your Mac, from your disc, when you install: the download holds none of the game. The translated code is checked file by
  file against the code this release was tested with.
- **A runtime stands in for the console.** What the game asked of the Xbox 360's kernel and system (threads, files,
  saves, timers, the controller) is done by the SpeedBreaker runtime with macOS. Memory is laid out as on the console, so
  the game's pointers work unchanged.
- **Graphics:** the game still writes the Xenos chip's command lists. The runtime reads them, translates the chip's
  shaders to SPIR-V and draws with Vulkan, which MoltenVK runs on Metal, at a higher resolution, then anti-aliases and
  scales the picture for your screen.
- **Sound:** the game mixes its own sound in software (EA's audio library); the runtime plays it through SDL. The movies
  are the game's own VP6 files, decoded by the game.
- **Hand-written parts** for this game (`runtime/game/hp5/`): a few functions the console's libraries need (the thread
  exit code), and the 60 fps option, which changes the game's picture step while its world keeps its fixed 20 Hz step.
  Addresses and the findings behind them: [docs/PORTING.md](docs/PORTING.md).

## Architecture

### From your disc to the app (once, when you install)

```mermaid
flowchart LR
    ISO["your disc image<br/>(Xbox 360, USA)"] -->|"import, SHA-256 of every file"| GAME["the disc's files<br/>Application Support"]
    GAME -->|"default.xex"| XR["XenonRecomp<br/>(in the kit, arm64)"]
    XR --> CPP["the game's code as C++<br/>(checked against the tested one)"]
    CPP --> CLANG["clang<br/>(Command Line Tools)"]
    KIT["installer kit: the runtime as compiled objects,<br/>FFmpeg-XMA, SDL3, Vulkan loader, MoltenVK"] --> CLANG
    GAME -->|"title image"| ICON["the app's icon"]
    CLANG --> APP["Harry Potter and the Order of the Phoenix.app"]
    ICON --> APP
```

### While you play

```mermaid
flowchart TB
    subgraph game["the game (translated to C++)"]
        CODE["the game's functions<br/>+ hand-written hooks (runtime/game/hp5)"]
    end
    subgraph runtime["SpeedBreaker runtime"]
        KRN["kernel and XAM: threads, files,<br/>saves, timers, vblank"]
        PAD["controllers and keyboard (SDL3)"]
        APU["audio out (SDL3), XMA (FFmpeg)"]
        CP["command processor:<br/>the Xenos command lists"]
        GPU["renderer: shaders to SPIR-V,<br/>EDRAM, textures"]
        MENU["settings menu (Dear ImGui)"]
    end
    PAD --> CODE
    CODE --> KRN
    CODE --> APU --> SPK["your speakers"]
    CODE --> CP --> GPU --> VK["Vulkan on Metal (MoltenVK)"]
    MENU -->|"drawn over the frame"| VK
    VK --> SCREEN["your screen"]
```

### The repository

| Folder | What |
|---|---|
| `runtime/` | the SpeedBreaker runtime (kernel, GPU, audio, input, settings menu, reports) and this game's hooks (`game/hp5/`) |
| `config/hp5/` | XenonRecomp's configuration for this game's `default.xex` (addresses and jump tables only) |
| `recomp/` | builds the translated code into a library |
| `thirdparty/` | XenonRecomp (hedge-dev's, with this project's patches applied) and extract-xiso, vendored |
| `patches/` | the patches on XenonRecomp (`xenonrecomp/`, 0001-0014) and on FFmpeg (`ffmpeg/`) |
| `installer/`, `mac/` | the installer app and the scripts it runs on the player's Mac (disc import and check, build, icon, app) |
| `tools/` | the installer kit and DMG, the LGPL source archive, the boot check, the publish check |
| `scripts/` | dependencies, dev runs and screenshots, the recompiler's setup, the Mac app, disassembly |
| `survey/` | the tools that found this game's functions, jump tables and data in the XEX |
| `tests/` | unit tests (ctest) and `dmg_no_game_code.sh`: the DMG holds no game code or data |
| `docs/` | how the port was made, where the runtime and the recompiler came from (`upstream-patches/`) |

Everything the port is built from is in this repository; at build time only pinned source archives are downloaded (SDL3,
the Khronos libraries and FFmpeg, by `scripts/macos/build_deps.sh`). The repository and the DMG hold no game files and no
translated code.

### Build from source (macOS, Apple Silicon)

```sh
brew install cmake ninja llvm sdl3 glslang molten-vk vulkan-loader vulkan-headers
scripts/setup_tools.sh                       # XenonRecomp (thirdparty/, patched), extract-xiso, FFmpeg-XMA into tools/
# Your disc's files into game-hp5/files (data*.big, default.xex, movies*.big, music.big), then:
scripts/recomp_hp5.sh                        # XenonRecomp: default.xex -> ppc-hp5/
cmake -S . -B build/hp5 -G Ninja -DCMAKE_BUILD_TYPE=Release -DSB_GAME=hp5 -DSB_TESTS=ON \
  -DCMAKE_C_COMPILER=/opt/homebrew/opt/llvm/bin/clang -DCMAKE_CXX_COMPILER=/opt/homebrew/opt/llvm/bin/clang++
cmake --build build/hp5 && ctest --test-dir build/hp5 -j4
tools/smoke.sh                               # boot check: 60 s, START, the settings menu, the last frame not black
scripts/run_dev.sh /tmp/hp5-run 600          # play this build with a throwaway HOME (SAVE_FROM=<save folder>)
scripts/macos/build_deps.sh build/deps       # once, for the DMG: SDL3, Vulkan loader, glslang, SPIRV-Tools, FFmpeg-XMA for macOS 15
tools/make_dmg.sh                            # the installer DMG (build/kit with Apple's clang), checked by tests/dmg_no_game_code.sh
tools/publish_check.sh                       # before a push: no game files, nothing large, no secrets
```

The players' build is `tools/make_dmg.sh`'s: Apple's clang, as on the player's Mac; it also writes the LGPL source
archive (`tools/make_source_archive.sh`). How the kit works: [docs/PORTING.md](docs/PORTING.md), "Release kit".

**Diagnostics.** The runtime's environment variables keep SpeedBreaker's `NFSMW_` names: `NFSMW_GAME_DIR=<folder>` (the
game's files), `NFSMW_GAMEPLAY_FPS=60`, `NFSMW_RESOLUTION=1x`, `NFSMW_INPUT_SCRIPT="12:START,50:DOWN,52:A,..."` (scripted
controller input), `NFSMW_UI_KEYS="20:F1"` (scripted keys), `NFSMW_CHECK_PRESENT_SEC=<s>,...` (save the presented frame),
`NFSMW_DUMP_FRAMES=<dir>`, `NFSMW_PERF_OVERLAY=1`, `NFSMW_DRAW_LOG_FRAME=<n>`; every setting has one (the menu shows it).
The installer: `HP5_IMPORT_ISO=<iso>`, `HP5_INSTALL_DIR=<folder>`, `HP5_NO_UI=1`, `HP5_BUILD_JOBS=<n>`.

## Thanks

To everyone whose work this is built on:

| Project | Author | What it gives this port | License |
|---|---|---|---|
| [SpeedBreaker](https://github.com/SpeedBreakerProject) ([Carbon](https://github.com/SpeedBreakerProject/speedbreaker-carbon)) | project(u) and SpeedBreaker contributors | the whole runtime: kernel, Xenos GPU on Vulkan, audio, input, settings menu, reports | GPL-3.0-or-later |
| [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) | hedge-dev (Skyth and contributors) | the Xbox 360 translator and its XEX loader | MIT |
| [Unleashed Recompiled](https://github.com/hedge-dev/UnleashedRecomp) | hedge-dev | parts of the kernel, XAM, memory and threads, adapted in SpeedBreaker | GPL-3.0-or-later |
| [Xenia](https://github.com/xenia-project/xenia) | Ben Vanik and Xenia contributors | the Xenos GPU headers; the reference for the kernel and GPU | BSD-3-Clause |
| [simpsons-recomp](https://github.com/steph2cx/simpsons-recomp) | steph2cx | a reference for the traps of an EA 2007 game on XenonRecomp (read, no code taken) | |
| [NFSU2Deadware](https://github.com/LeoDeadware/NFSU2Deadware) | LeoDeadware | the installer model, kit and icon scripts the series adapts | MIT |
| [FFmpeg](https://ffmpeg.org) | the FFmpeg developers | XMA audio decoding (with SpeedBreaker's patch) | LGPL-2.1-or-later |
| [SDL3](https://github.com/libsdl-org/SDL) | Sam Lantinga and SDL contributors | window, input, controllers, sound | Zlib |
| [MoltenVK](https://github.com/KhronosGroup/MoltenVK), [Vulkan Loader](https://github.com/KhronosGroup/Vulkan-Loader), [glslang](https://github.com/KhronosGroup/glslang), [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools) | The Khronos Group and others | Vulkan on Metal, shader compiling | Apache-2.0, BSD-3-Clause |
| [Dear ImGui](https://github.com/ocornut/imgui) | Omar Cornut | the settings menu's drawing | MIT |
| [libmspack](https://github.com/kyz/libmspack), [tiny-AES-c](https://github.com/kokke/tiny-AES-c), [SIMDe](https://github.com/simd-everywhere/simde), [toml++](https://github.com/marzer/tomlplusplus), [{fmt}](https://github.com/fmtlib/fmt), [xxHash](https://github.com/Cyan4973/xxHash), [o1heap](https://github.com/pavel-kirienko/o1heap), [QR Code generator](https://github.com/nayuki/QR-Code-generator), [FSR 1](https://github.com/GPUOpen-Effects/FidelityFX-FSR) | their authors | XEX decompression and decryption, SIMD, settings, text, hashes, the heap, upscaling | LGPL-2.1, Unlicense, MIT, BSD |
| [extract-xiso](https://github.com/XboxDev/extract-xiso) | in and XboxDev | unpacking disc images (developers only) | BSD-style |

The license texts are in [LICENSES/](LICENSES/) and in the installer (`Contents/Resources/kit/licenses/`); details in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## License

GPL-3.0-or-later ([COPYING](COPYING), [NOTICE](NOTICE)), as SpeedBreaker. The runtime's files keep their authorship
(project(u) and the SpeedBreaker contributors; hedge-dev's where adapted from Unleashed Recompiled); where the runtime and
the recompiler came from is in [docs/upstream-patches/](docs/upstream-patches/), and this project's changes are in its
history. **If you reuse this code, keep the credit to those projects and their links**, as we do. The installer kit
carries FFmpeg and libmspack (LGPL-2.1) as libraries linked on your Mac, so they can be relinked with your own versions;
their complete source is published next to each release as
`Harry-Potter-Order-of-the-Phoenix-<version>-third-party-source.tar.xz`.

## Legal notice

Unofficial fan project, not affiliated with or endorsed by Warner Bros., Electronic Arts or Microsoft. Harry Potter
characters, names and related indicia are trademarks of and © Warner Bros. Entertainment Inc.; the game was developed by
EA UK and published by Electronic Arts Inc.; Xbox 360 is a trademark of Microsoft. This repository and its releases
contain no game code and no game data: you need your own legally obtained copy of the game, and the game is built from
it on your own Mac.

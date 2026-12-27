<p align="center"><img src="docs/screenshots/hp5/logo.webp" alt="Harry Potter and the Order of the Phoenix title screen" width="640"></p>

# Harry Potter and the Order of the Phoenix for Mac

*Harry Potter and the Order of the Phoenix* (Xbox 360, 2007) as a native app for Apple Silicon Macs.

**[Download](https://github.com/sanyokkua/hp5-ootp-x360-port/releases/latest)** · [Install](#install) · [Controls and settings](#controls-and-settings) · [Player guide](docs/player-guide.md) · [Problems?](docs/troubleshooting.md)

More games ported to the Mac are on this site: **[Mac Game Ports](https://sanyokkua.github.io/porting-kit/)**

> [!IMPORTANT]
> This is an unofficial fan project, made in free time. No game files are included: you need your own copy of the game.

| | |
|---|---|
| Game | Harry Potter and the Order of the Phoenix |
| Developer, publisher | EA UK; Electronic Arts |
| Year, genre | 2007, action-adventure |
| Ported from | Xbox 360, USA disc |
| Runs on | Macs with Apple Silicon (M1 or newer), macOS 15 or newer |
| Status | **Partly tested**, version 0.2.0: the story up to the Gryffindor common room in Hogwarts (6 %) |

## About

Harry Potter and the Order of the Phoenix is an action-adventure that follows the film. You explore Hogwarts, cast spells, fight duels and play the
story.

This port turns the original Xbox 360 program into a Mac program. It is not an emulator. An installer on your Mac builds the game
from your own disc image. The levels, music and movies come from your disc.

What is added:

- 60 pictures a second in levels and menus, or 30 as on the Xbox 360;
- a sharper picture, up to 5 times the original resolution, with smoother edges;
- picture settings: colors, brightness, contrast and sharpening;
- your saves and settings from version 0.1 are copied over;
- a settings menu over the game;
- any controller that macOS supports, or the keyboard.

The project is worked on when there is free time, so answers and fixes can take a while.

## Screenshots

| | |
|---|---|
| ![The main menu, a newspaper page with New Adventure chosen](docs/screenshots/hp5/04-menu-main.webp) | ![The pause menu in Hogwarts with Save adventure and Spell list](docs/screenshots/hp5/06-menu-pause.webp) |
| Main menu | Pause menu |
| ![Harry in the sunny courtyard of Hogwarts](docs/screenshots/hp5/05-gameplay-hogwarts.webp) | ![Harry drives two dementors back with his wand in a dark underpass](docs/screenshots/hp5/02-gameplay-patronus.webp) |
| Hogwarts | The first fight |
| ![Harry learns a spell in a room with a family tree on its walls](docs/screenshots/hp5/01-gameplay-spell-lesson.webp) | ![Ginny talks to Harry beside tall windows in Grimmauld Place](docs/screenshots/hp5/03-gameplay-grimmauld-place.webp) |
| Spell lesson | A scene of the story |
| ![The settings menu with its Graphics page over the title screen](docs/screenshots/hp5/07-settings-graphics.webp) | |
| Settings menu | |

**The macOS security warning.** It comes once, when you open the installer ([what to do](docs/troubleshooting.md#macos-blocks-the-installer)). The picture is an example: your installer has another name.

<img src="docs/screenshots/macos/2-open-anyway.webp" width="260" alt="macOS asks whether to open the installer, with the buttons Open Anyway and Done">

**Resolution Scale**, a part of the same moment:

| 1x (original) | 2x | 4x |
|---|---|---|
| ![Harry from behind at 1x, with hard steps along his hair](docs/screenshots/hp5/compare-scale-1x.webp) | ![The same moment at 2x](docs/screenshots/hp5/compare-scale-2x.webp) | ![The same moment at 4x, with fine lines in his hair](docs/screenshots/hp5/compare-scale-4x.webp) |

## Install

**You need:**

- a Mac with Apple Silicon and macOS 15 or newer;
- your own disc image (ISO) of the **USA** Xbox 360 version. Other versions do not work;
- 7 GB of free disk space;
- Apple's free Command Line Tools. The installer tells you if they are missing and how to get them.

**Steps:**

1. Download [`Harry-Potter-and-the-Order-of-the-Phoenix.dmg`](https://github.com/sanyokkua/hp5-ootp-x360-port/releases/latest/download/Harry-Potter-and-the-Order-of-the-Phoenix.dmg), always the newest version, and open it. What is new and the checksum: [Releases](https://github.com/sanyokkua/hp5-ootp-x360-port/releases/latest).
2. Open the installer in the window that appears. macOS blocks it the first time, because the app is not checked by Apple. Close the message, open **System Settings > Privacy & Security**, scroll down and click **Open Anyway** ([steps with pictures](docs/troubleshooting.md#macos-blocks-the-installer)).
3. Drop your disc image on the window. The installer shows which game it found. Click **Continue**.
4. Check the folders, click **Install** and wait.
5. Play. **Harry Potter and the Order of the Phoenix** is in your Applications folder.

**First start:** it is quick. The installer has already prepared the graphics (shaders): 2 to 4 of the 4 to 6 minutes an installation took on a busy M1 Pro.

To update, download the new installer, open it and choose **Rebuild**. From version 0.1, run the new installer with your disc image instead. To remove the game, open the installer and choose **Remove**. Your saves are kept unless you choose to delete them. More: [Player guide](docs/player-guide.md#update-and-remove).

## Controls and settings

A controller works as on the Xbox 360. These are the main keys of the keyboard.

| Controller (Xbox / PlayStation) | Keyboard |
|---|---|
| Left stick | W, A, S, D or the arrows |
| Right stick | I, J, K, L |
| **A** (Cross) | Space, Return |
| **B** (Circle) | Esc, Backspace |
| **X** (Square) | Left Shift |
| **Y** (Triangle) | F |
| **Start** (Options) | P |
| **Open the settings menu**: Back + Start (Share + Options) | **F1** or **Cmd+,** |

On a MacBook, press **fn+F1**.

The settings menu opens over the game, and most changes work at once. Each setting has a short explanation.

| Section | What you can change |
|---|---|
| Graphics | full screen, VSync, resolution, anti-aliasing, sharpening, colors, frame rate, FPS numbers |
| Sound | volume, mute, silence while another app is in front |
| Controls | vibration, dead zones, keyboard, your own keys, a controller test |
| Other | open the folders with game files, saves and logs; reset all settings |

All settings, saves and folders are described in the [Player guide](docs/player-guide.md).

## Known issues

- The settings menu does not pause the game. Pause the game first.
- A thin line can cross the paper of the autosave notice.
- After a macOS update the next start prepares the graphics again, once.
- Tried in this version: the story up to the Gryffindor common room in Hogwarts, 6 % of the game.
- 4x, or 3x with 4x Anti-Aliasing, does not hold 60 pictures a second evenly in Hogwarts.

Full list and solutions: [Troubleshooting](docs/troubleshooting.md).

## Build the installer yourself

You need the items from [Install](#install), plus [Homebrew](https://brew.sh).

```sh
git clone https://github.com/sanyokkua/hp5-ootp-x360-port.git
cd hp5-ootp-x360-port
brew install cmake ninja
/usr/bin/python3 -IB mac/copy_disc.py --game hp5 <your disc image> game/hp5
tools/build.sh hp5
tools/make_dmg.sh <your disc image> build/release/hp5
```

The last command writes the installer (`.dmg`) into `build/dmg/`. Each step, tests and debugging: [Development](docs/development.md).

## What is in this repository

| Folder | What is inside |
|---|---|
| `games/hp5/` | code and settings made for this game |
| `engine/` | the replacement for the Xbox 360: system, graphics, sound, controllers |
| `overlay/` | the settings menu |
| `installer/`, `mac/` | the installer and the steps it runs on your Mac |
| `tools/`, `tests/` | build tools and checks |
| `third_party/` | a sound decoder of the Xbox 360 ports; this game does not use it |
| `docs/` | documentation |

| Document | For |
|---|---|
| [Player guide](docs/player-guide.md) | all controls and settings, saves, folders, update, remove |
| [Troubleshooting](docs/troubleshooting.md) | known issues, solutions, how to report a problem |
| [Architecture](docs/architecture.md) | how the port works |
| [Development](docs/development.md) | build, run, test, release |
| [Game notes](docs/games/hp5.md) | supported disc and checksums, facts about the game, fixes |
| [All documents](docs/README.md) | the full list, with the notes about each game |
| [Changelog](CHANGELOG.md) | what changed in each version |

This port is made with the [porting kit](https://github.com/sanyokkua/porting-kit), shared by all ports in this series.

## Credits

| Project | Author | Used for | License |
|---|---|---|---|
| [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) | hedge-dev and contributors | translating the Xbox 360 program | MIT (its disassembler GPL-2.0-or-later) |
| [Xenia](https://github.com/xenia-canary/xenia-canary) | Ben Vanik and contributors | reading the Xbox 360 program | BSD-3-Clause |
| [simde](https://github.com/simd-everywhere/simde) | simde contributors | vector instructions of the translated program | MIT |
| [FFmpeg](https://ffmpeg.org) | FFmpeg team | a sound decoder in the app; this game does not use it | LGPL-2.1-or-later |
| [SDL3](https://github.com/libsdl-org/SDL) | SDL team | window, sound, controllers | Zlib |
| [Dear ImGui](https://github.com/ocornut/imgui) | Omar Cornut | drawing the settings menu | MIT |
| [Roboto](https://fonts.google.com/specimen/Roboto) | Google | font of the settings menu | Apache-2.0 |

Full list with license texts: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## License

The project is under the [MIT license](LICENSE). The translator, a build tool of its own, holds one GPL part and one LGPL part. Details: [NOTICE](NOTICE). The license covers this project's code only, not the game.

## Legal notice

This project is not affiliated with or endorsed by Warner Bros., Electronic Arts or Microsoft. Harry Potter characters, names and related indicia are trademarks of and © Warner Bros. Entertainment Inc. Xbox 360 is a trademark of Microsoft. All other trademarks belong to their owners.

This repository and its downloads contain no game code and no game files. You need your own legally obtained copy of the game. Please do not ask for game files.

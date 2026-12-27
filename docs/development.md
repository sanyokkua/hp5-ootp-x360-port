# Development

Build, run, test and release. How the parts fit together: [Architecture](architecture.md). Rules: [AGENTS.md](../AGENTS.md).

## What you need

- A Mac with Apple Silicon, macOS 15 or newer, Apple's Command Line Tools and [Homebrew](https://brew.sh).
- Your own disc image of a supported version ([game notes](games/hp5.md#supported-discs)).

## Build and run

From the root of the repository. Disc files go to the ignored folder `game/<id>/`.

```sh
brew install cmake ninja                                     # for SDL3, which the build makes into build/deps
/usr/bin/python3 -IB mac/copy_disc.py --game hp5 <disc image> game/hp5
tools/build.sh hp5                                     # translate and build, as the installer does; TRANSLATE=1: translate again
tools/play.sh hp5                                      # play this build, with a player folder of its own
```

## Tests

```sh
games/hp5/tests/test.sh                                      # the picture step of 30 and 60
tests/host_test.py build/host-test                           # the window, the settings menu and a pad without a game
installer/test.sh
/usr/bin/python3 -IB -m unittest discover -s tests -p 'test_*.py'
```

## Diagnostics

| Variable | What it does |
|---|---|
| `HP5_NO_UI=1` | the installer without a window |
| `HP5_IMPORT_ISO`, `HP5_INSTALL_DIR`, `HP5_DATA_DIR` | its disc image, app folder, data folder |
| `HP5_ACTION` | `install`, `rebuild` or `remove` |
| `HP5_DELETE_SAVES=1` | `remove` also deletes saves and settings |
| `HP5_STOP_AFTER=<step>` | stop after an install step |
| `HP5_OVERLAY_SCRIPT="<seconds>:<action>,..."` | drive the settings menu |
| `HP5_OVERLAY_SHOT=<prefix>` | save pictures of it |
| `HP5_FRAME_RATE=60`, `HP5_SCALE=3`, ... | one row of the settings menu for one run; the names are in `engine/x360/host/rows.cpp` and `games/hp5/game.cpp` |
| `X360_LOG_STDERR=1`, `X360_NO_DIALOG=1` | the log goes to the terminal; no message windows |
| `X360_PAD="12:START,40-60/3:A"` | a controller that plays by a script (`engine/x360/host/pad_script.cpp`) |
| `X360_GPU_DUMP=N`, `X360_DUMP_DIR=<folder>` | saves every Nth picture |
| `X360_GPU_STATS=N`, `X360_GPU_TRACE=N` | where the time went; one line for each draw of frame N |
| `X360_GPU_CAPTURE=N` | frame N for `tests/gpu_play`. It holds game data: never publish it |
| `X360_PICTURE_LOG=1`, `X360_MOTION_LOG=1` | the time of every picture on the screen; the movement in it (`tools/motion_report.py`) |

With a throwaway `HOME` the installer refuses `/Applications`: set `HP5_INSTALL_DIR` too.

## Make the installer

```sh
tools/make_dmg.sh <disc image> build/release/hp5   # into build/dmg/; checks that no game code is inside
```

## Release

1. Change `VERSION`, `installer/installer.json` and `CHANGELOG.md`. The newest section of the changelog becomes the release page: its form is in the
   porting kit's [release notes rules](https://github.com/sanyokkua/porting-kit/blob/main/docs/release-and-installer.md#10-release-notes).
2. `python3 tools/kit_check.py .` and `tools/publish_check.sh`.
3. In the porting kit: `/usr/bin/python3 -IB tools/docs_check.py --release <this repo>`.
4. Make the installer, install from it with a throwaway `HOME` and `HP5_INSTALL_DIR`, play.
5. Make the text of the release page, in the porting kit: `/usr/bin/python3 -IB tools/release_notes.py <this repo> <the .dmg>`.
6. Push, tag and release only after explicit approval.

The full list: the porting kit's [release-and-installer.md](https://github.com/sanyokkua/porting-kit/blob/main/docs/release-and-installer.md).

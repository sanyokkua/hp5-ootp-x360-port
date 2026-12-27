# Game notes: Harry Potter and the Order of the Phoenix (Xbox 360)

Facts about this game for developers and AI agents. Causes and evidence: [port notes](../PORTING-hp5.md).

## The game

| | |
|---|---|
| Developer, publisher | EA UK; Electronic Arts ([source](https://en.wikipedia.org/wiki/Harry_Potter_and_the_Order_of_the_Phoenix_(video_game))) |
| Year | 2007 |
| Engine | EA UK's own engine with Havok physics (porting kit: `docs/engines/ea-uk-x360-hp5-hp6.md`) |
| Parts named in the program | `eauk_shadercore`, `eauk_lion`, `eauk_renderframework`, `eauk_gameframework`; `rw::core`, `rw::audio::core`, RealCore 6.27.01, Tb audio, `EA::Jobs`, `HPTrinityCore` |
| Program | code at 0x82110000 to 0x826EB9C4, with an exception table (`.pdata`) |
| Original picture and speed | drawn at 1280x736, shown as 1280x720; 30 pictures a second in levels, 60 in films |
| Files on the disc | `default.xex` (the program); `data.big`, `data2.big`, `data3.big` (levels, models, speech); `movies.big`, `movies2.big` (55 VP6 films); `music.big` |

## Supported discs

| Version | Works | Program | SHA-1 or SHA-256 of the program |
|---|---|---|---|
| USA, title id 45410819 | yes | `default.xex`, 8,105,984 bytes | SHA-256 `9c59b114c4a7603050e0c7ae5d2a70965245ca8f50bb3814e330216f4fb88b00` |

How the installer recognises the disc: the title id and the SHA-256 of `default.xex`. Every other file is compared with
`games/hp5/files.json` while it is copied:

| File | Bytes | SHA-256 |
|---|---|---|
| `data.big` | 1,173,675,101 | `2f5f3738cb90cd5190515b1619c277264fb453d5aa308dd1765aa3d098b08eea` |
| `data2.big` | 1,165,185,472 | `012503f8e7da55e8f177c93a14d0673ce2c073ebb00c7f96915a3c2113365754` |
| `data3.big` | 335,320,896 | `55fe408b39a900a829b937e6f6eb64e512cafc8f2f082b238b6c67ef9ffe7a95` |
| `movies.big` | 1,165,554,148 | `bbdda6ca633946acff962e8105f8942fc2eb3cb1f537be6c7a7b3828d64e422d` |
| `movies2.big` | 845,114,752 | `10723c8f7a9c615d4ee88fe2831586779131253c1864b1add425711230a00783` |
| `music.big` | 145,406,208 | `4f44b7099e676a287f4f96bf36d43741a2066e67ef269e03b9ff706df17c01c5` |

## What is special in this game

- **Clock:** the world and the physics move 20 times a second (50 ms). A second clock says how often a picture is drawn; the game itself places
  things between two world steps. So 60 pictures a second need no change of the world.
- **Shown picture:** the game sets the console's scaler to source 1280x736, output 1280x720.
- **Not used:** occlusion queries and tiled drawing with predicates; neither was seen in the scenes looked at.
- **Counted in pictures or steps:** the present counter `8286C8D0` is only written; `8286C720` counts world steps; the loading screen skips its first
  5 pictures. The program's `TrinitySequencer` fits its scenes to their sound.
- **Full-screen passes** are quads from 0 to the target's size with the pixel centres of Direct3D 9; depth is reversed.
- **Films:** VP6, decoded by the game. Most show a picture each refresh; films named `OCC_*` only shorten the picture step.
- **Sound:** the game mixes everything itself. The console's XMA decoder is not used.
- **Shaders:** all 215 lie inside `default.xex`, 4 for vertices and 211 for pixels. The 597 packages of the disc hold none.
- **Blending:** a table of 26 ways, built once at the start. A material names one by its number.
- **Packages:** `.rpk` files are RefPack (bytes `15 FB`, size as a big-endian number, then the data: chunks `STRM`, `AGRP`, `GHDR`, `ASET`), inside BIGF archives. `.sdt` files are speech.
- **Language:** the disc has English speech only.

- **Settings:** the menu has no Aspect Ratio, Ambient Occlusion, Detail Distance, Motion Blur or Bloom row: nothing in this game
  is behind them yet. Anti-Aliasing adds samples to the scene through `gpu_options.scene_pitch = 1280`.
- **Version 0.1:** its saves, game profile, settings and changed keys are copied once at the first start
  (`engine/x360/host/import_old.cpp`). The installer does not recognise a 0.1 install: it installs from the disc again.

## Traps

| What happens | Why | What to do |
|---|---|---|
| The picture grows brighter until it is white | the scene (1 sample, 1280 wide) is cleared by a rectangle with 4 samples, 640 wide, over the same memory | the clear must reach both views; look at the first level |
| Films run at double steps at 30 | the hook took a film's own short step for its halved one | `games/hp5/picture_step.h` and its test |
| A crash about 106 seconds into a new game | a jump to 825201C8 was dropped by an old translator | check that it is a function after each change of the translator |

## Addresses and hooks

Valid only for the program above. How we know: read in the code, seen in a run, or concluded.

| What | Address | How we know |
|---|---|---|
| Present interval of Direct3D, hooked | `82594318` | read; seen at 30 and 60 |
| One turn of the main loop, hooked | `8236A1D0` | read; seen in a run |
| Picture step; refreshes for each picture | `828E7460`; `827F40FC` | read |
| World step (50 ms) | `828E7468` | read |
| Builds the table of blend modes; the table | `823F8770`; `829E2748`, 136 bytes an entry | read; one value agrees with a run |
| Applies a blend mode | `824BB1F8` | read |
| Main loop, down to its one turn | `8234F668`, `82358FA0`, `8236A1D0` | read |
| Clocks: real time, picture, world (+0, +8, +16); a gap is cut to 100 ms | `828E7470` | read |
| Draws and presents a picture; sets 30 at the start | `82358B80`; `823585F8` (byte `8274D96E`) | read |
| One world step; its listener's table | `823587D0`; `820CB2B4` | read |
| Step of the Havok world, made in | `82514078`, `82417970` | read |
| Film player: sets one refresh, puts it back | `823781C0`; `82378780` | read |
| Direct3D's swap scheduler; its refresh handler | `825A70F8`; `825A6F48` | read |
| Direct3D device | pointer at `8286EBAC` | read |
| `memset` | `82564170` | read |

## Fixes

| Problem | Cause | Fix | Log |
|---|---|---|---|
| Anti-Aliasing did nothing | the scene has no samples of its own to add to | `gpu_options.scene_pitch = 1280` | [section 5](../PORTING-hp5.md#5-anti-aliasing) |
| 30 pictures a second only | each picture stays for two refreshes | one refresh and half the picture step, as a choice | [section 3](../PORTING-hp5.md#3-pictures-a-second) |

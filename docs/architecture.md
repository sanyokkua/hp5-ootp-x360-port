# Architecture

How the port works. Building it: [Development](development.md). Facts about one game: [game notes](games/hp5.md).

## In short

The game's program was written for the Xbox 360, whose processor a Mac cannot run. The installer translates it once into C++ and
compiles it for the Mac. The port's runtime answers what the program asks of the console: files, threads, graphics, sound and
controllers. Graphics go to Metal directly. The game's shaders lie inside its program: they are translated and compiled while the port is
installed; after an update of macOS the game does it again before its menu. A state that the preparation did not foresee is compiled while you play. Two small hand-written hooks let the game draw 60 pictures a second instead of 30. The game's own
code decides everything else.

## From your disc to the app

Once, when the player installs:

```mermaid
flowchart LR
    ISO["disc image<br/>(Xbox 360)"] -->|"check, copy"| GAME["the disc's files"]
    GAME -->|"the game's program"| RC["translator"]
    RC --> SRC["the program as C/C++"]
    SRC --> CLANG["clang<br/>(Command Line Tools)"]
    KIT["from the installer: runtime,<br/>settings menu, libraries"] --> CLANG
    CLANG --> APP["the app"]
    GAME -->|"title picture"| APP
```

## While you play

```mermaid
flowchart TB
    INPUT["controller, keyboard"] --> MENU["settings menu"]
    INPUT --> CODE["the game's program and hooks<br/>(the game's own threads)"]
    CODE --> SYS["kernel layer: files, threads,<br/>time, saves"]
    CODE -->|"command list"| GPU["thread 'gpu commands':<br/>commands to Metal"]
    CODE -->|"mixed sound"| SND["thread 'sound device'"]
    GPU --> PIC["thread 'picture':<br/>shape, colors, settings menu"]
    MENU --> PIC
    PIC --> SCREEN["screen"]
```

Each thread of the console's program is a thread of the Mac. `console clock` gives the program its 60 refreshes a second.
`gpu pipelines` compiles what was not prepared; with a complete preparation it has nothing to do.

## Parts

| Part | Where | What it does |
|---|---|---|
| Translator | `tools/recomp/` | finds the functions and jump tables, turns PowerPC code into C++ |
| Processor and memory | `engine/x360/cpu/` | the console's registers, memory and vector instructions |
| System | `engine/x360/kernel/` | files, threads, events, saves, the player's profile |
| Graphics | `engine/x360/gpu/` | reads the console's command list, translates shaders, draws with Metal |
| Sound | `engine/x360/audio/` | takes the sound the game has mixed and plays it |
| Window and settings | `engine/x360/host/` | window, picture, controllers, folders, the shared settings |
| This game | `games/hp5/` | hooks for 60 pictures a second, the list of shaders, the game's own rows |
| Settings menu | `overlay/`, `games/hp5/game.cpp` | the menu over the game and its rows |
| Installer | `installer/`, `mac/` | checks the disc, copies its files, translates, compiles, makes the app |

The files listed in `kit.lock` are the porting kit's and are the same in every port.

## Different from the console

- **On purpose:** a higher picture size, smoother edges and slanted textures, 60 pictures a second, picture colors, your own keys. Each one is
  a choice; the original is always there.
- **Not changed:** the game's speed and rules. The world moves in the console's own steps, 20 a second, at both frame rates. The game
  itself draws the pictures between two steps.
- **Not there:** Xbox Live, a second player's profile, the console's own screens (guide, friends, marketplace).

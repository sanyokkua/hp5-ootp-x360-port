# Harry Potter and the Order of the Phoenix: port notes

Causes, fixes and evidence for version 0.2.0. It runs on the porting kit's own Xbox 360 layer; of this game's own is `games/hp5/`. Every number is measured;
what is only read in the program says so. Measured on an M1 Pro. Facts and addresses in short: [game notes](games/hp5.md).

## 1. Translation

| | |
|---|---|
| Program | default.xex, USA, title id 45410819, SHA-256 in games/hp5/game.json; basic compression |
| Functions | 42,831 (18,517 named by the exception table, the rest found by tools/recomp/analyse.py) |
| Jump tables | 498 |
| Output | 174 files, 110 MB |
| Unknown instructions | none in reachable code; one word that is no instruction, 000000CC at 825D2190, a debug trap behind a function's end |
| Branches to where no function starts | 0 |

No list of addresses had to be written by hand. Three kinds of place are easy to translate wrongly here; check them after every change of the translator:

- `825201C8` is reached only by plain branches and has no entry in the exception table. Dropped, it leaves a structure unwritten and the game crashes about
  106 seconds into a new game, at the swing. A branch to where no function starts must stop the translation.
- `memset`, `82564170`, goes on after its `bdzlr`. Cut there, the last one or two bytes stay unset for some lengths.
- The three tables of short offsets (8252027C, 825AE224, 82632604) must hold every target.

## 2. The scene grew brighter until it was white

The game clears its 1280x736 scene (one sample, 1280 wide in the console's graphics memory) with one rectangle of 4 samples, 640 wide, over the same memory. When each view of
that memory is a picture of its own, the clear never reaches the scene: its depth only grows, old pixels stay, and four passes that add light repeat on
top of them. A clear must reach every view of the memory it covers. In 260 seconds of a new game the picture does not grow brighter.

## 3. Pictures a second

The world and the physics step 20 times a second (828E7468 = 50 ms); Havok is stepped once in each. Between two steps the game itself draws pictures, one for
every step of a second clock (828E7460), and gives each two refreshes of the screen (827F40FC, 1 in films). "60" makes the two one: present interval (82594318)
and half the picture step. At 30 no bit differs from the console's.

Films set one refresh themselves (823781C0) and put two back at their end (82378780). Those named `OCC_*` keep two and only shorten the step:
`picture_step.h` leaves these alone (test: games/hp5/tests/test.sh).

Measured: 600 pictures in 10.02 s in the underpass at 60. In 17 minutes at 3x and 60 every full minute had 59.8 to 60 pictures a second. The game's speed at 60
against 30 is not measured.

## 4. Compiled ahead

All 215 shaders lie inside the program: 4 vertex shaders (`xyz_normal_uv_uber`, `skinned_uber`, `xyz_col`, `vsPSAA`) and 211 pixel shaders, one for each mix of light, bumps,
reflection and mask of the engine's `shadertype_*`. All 597 packages of the disc were unpacked in memory: none holds a shader. games/hp5/shaders.cpp reads them from
the player's own program.

The ways to blend are the engine's own table, built once by 823F8770: 26 entries, each a blend and a colour mask; a material picks one by number (low 5 bits of its
halfword at +4) and asks for the alpha test beside it. They were read in that function, not recorded from a run. Every pair is prepared for all of them, with a depth
surface. Prepared as well, because the game draws them:

- the vertex shaders of flat pictures and of models without a depth surface, also with alpha alone;
- Direct3D's own clear (8200D140, 8200D118), with 4 samples;
- the models of the courtyard, which write alpha too (mask F, blend 07060706), with 1, 2 and 4 samples.

33,908 pipelines in all. The installer prepares them; the game opens them in about half a second. Prepared again at a start: after an update of macOS, on other graphics, or with
another build of the program. In the runs since, from a new game to the common room, none was compiled in play. A state not named here would be compiled when it comes.

Open: a reader of the materials in the packages, which would name the exact pairs.

## 5. Anti-Aliasing

The game draws its scene without samples, so more samples had nothing to add to and the row did nothing. The scene is 1280 wide in memory:
`gpu_options.scene_pitch = 1280` tells the layer which picture is the scene. At 3x with 4x it is drawn 3840x2208 with 4 samples; 1,751 MB of graphics memory at most.

## 6. Looks like a fault and is none

- **Straight steps in the haze of the underpass.** The game's haze is flat sheets (one 256x128 texture whose alpha is 0 on every edge) that go through floor and
  walls. Drawn without the world, the same sheets fade softly everywhere (a recorded frame).
- **Doubled outlines during the spell.** The game draws a copy of the picture over itself.
- **Sirius is green in the kitchen.** His coat and Harry's jacket use the same two shaders, and the game gives the first of the four lights about four times
  the strength for him: 0.219 0.427 0.473 against 0.057 0.112 0.124. Not compared with a picture of the console.

Open: a line one pixel thin along the slant of the paper in the autosave notice. Not known if the console shows it.

## 7. For scripted play

- **The first fight:** the program (82160B40, 82163248) adds the way the right stick has gone since the last step and takes off a little with time, more while the
  stick rests. Ten points win a round, three rounds the fight. The stick from side to side every 0.1 s wins it; circles and slow flicks do not.
- **The first spell lesson** asks for the right stick down, twice, then up, twice. Any other motion lets it repeat. The second one, in the kitchen, asks for a circle.
- **Chapters:** the name at 0x20 of the save is only shown in the menu. `sub_822C28A0` is one step of the chapter loader (r3; [4] is its record: at 36 the chapter's name, at
  608 the step, 1 to 18). Step 10 hands the name to `sub_8240FDE0`, the chapter manager at 82B092B0 (664: the name now loaded). The test switch
  `HP5_TEST_CHAPTER=Hogwarts` (`games/hp5/testing.cpp`) changes the name at step 1.

Played through the story, without the switch, the game reaches the Gryffindor common room (6 %). A save made there names Hogwarts and continues there.

## 8. Update from version 0.1

Tested with a save and settings that 0.1.3 wrote, over an installed 0.1.3 (built from its tag, not the downloaded file).

- The installer asks for the disc image and uses the folder `game/` that is there. It stays after Remove, because the installer did not make it.
- The first start copies the save byte for byte and leaves `save/` and `settings.toml` as they are. The save is listed under Continue Adventure and plays on.
- Settings: Frame Rate 60 stays 60, scale 3x stays, brightness 2 becomes Gamma 115, volume 70 becomes 50 (the old scale was squared), vibration off stays off. With one changed
  key all old keys are taken over.
- Rebuild and Remove leave saves and settings unchanged. A disc image of another game is refused. Exit Game ends the game without a crash report.

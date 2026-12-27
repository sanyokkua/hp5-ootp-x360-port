# Settings audit

Status: version 0.2.0, 2026-12-26.

One line per row of the settings menu (F1). A row counts as proven only when its change was seen in this game: a picture, a log line, a measurement.
The rows come from the shared layer (`engine/x360/host/rows.cpp`); Frame Rate is this game's own (`games/hp5/game.cpp`). All values are kept in `settings.ini`.

| Page | Row | How it was looked at in this game | Status |
|---|---|---|---|
| Graphics | Display mode | full screen from the start of a run, 75 s in Hogwarts at four settings | partial: not switched while the game runs |
| Graphics | VSync | switched off in the running game, kept after a restart | partial: tearing not seen |
| Graphics | Resolution Scale (restart) | 2x: the log says 2560x1472 after a restart; 3x: 3840x2208, pictures of the park and the underpass | proven at 1x to 4x; 5x not tried. A new player starts at 3x |
| Graphics | Anti-Aliasing (restart) | 4x at 3x: the scene is drawn 3840x2208 with 4 samples (statistics in the log); before `scene_pitch` was set the row did nothing | partial: works, no picture with and without beside each other yet |
| Graphics | Anisotropic Filtering | 16x was on in the 3x run | partial: no picture with and without |
| Graphics | Sharpening | 100% in the main menu, the same place before and after: crisper letters and hand | proven |
| Graphics | Picture Look, Brightness, Contrast, Gamma, Saturation, Warmth | each changed alone in the main menu, a picture after each; kept after a restart | proven |
| Graphics | Frame Rate | changed in the running game: 30.0, then 60.0 pictures a second in the main menu; 600 in 10.02 s in the underpass | partial: the speed of the game at 60 against 30 is not measured |
| Graphics | Show FPS, FPS Corner, FPS Size | numbers appear, move to the right, grow; kept after a restart | proven |
| Sound | Master Volume, Mute, Mute in Background | changed in the running game, kept in `settings.ini`; the shared window test covers Mute; the game's sound plays, 1 gap in 17 minutes | partial: Mute not heard |
| Controls | Vibration, Stick Dead Zone, Trigger Dead Zone, Keyboard as Controller | Trigger Dead Zone and Keyboard as Controller changed in the running game and kept in `settings.ini`; Stick Dead Zone only shown; Vibration On is felt with a PS4 controller over Bluetooth | partial: not tried: Vibration Off, the effect of the dead zones |

Rows that this port does not show, because nothing in this game is behind them yet: Aspect Ratio, Ambient Occlusion, Detail Distance, Motion Blur, Bloom.

## Resolution Scale

The scene is 1280x736 in memory and shown as 1280x720, 16:9. Movies have their own size.

| Scale | Size drawn | Looked at |
|---|---|---|
| 1x | 1280x720 | yes |
| 2x | 2560x1440 | the main menu, with 2x anti-aliasing |
| 3x | 3840x2160 | yes, with 4x anti-aliasing: 1,247 MB of graphics memory at most |
| 4x | 5120x2880 | yes, in Hogwarts |
| 5x | 6400x3600 | no |

Speed at Frame Rate 60 in full screen, Hogwarts courtyard, walking and turning, 48 s each (Apple M1 Pro, 2026-12-26). A 60 Hz picture stays 16.7 ms:

| Resolution Scale | Anti-Aliasing | Pictures shown (2,880 = 60 a second) | At 16.7 ms | Longest |
|---|---|---|---|---|
| 2x | Original | 2,879 | 99.6 % | 33 ms |
| **3x** | Original | 2,879 | 99.2 % | 29 ms |
| 3x | 4x | 2,708 | 78 % | 229 ms (a pipeline was compiled then; prepared since: none compiled in a later run) |
| 4x | Original | 2,805 | 83 % | 42 ms |

3x is the highest step that holds 60 evenly, so a new player starts there.

# Player guide

How to use the port after it is installed. Installing: [README](../README.md#install). Something does not work:
[Troubleshooting](troubleshooting.md).

## Controls

A controller works as on the Xbox 360. Connect it before or while you play. The keyboard stands in for it:

| Controller (Xbox / PlayStation) | Keyboard |
|---|---|
| **A** (Cross) | Space, Return, keypad Enter |
| **B** (Circle) | Esc, Backspace |
| **X** (Square) | Left Shift |
| **Y** (Triangle) | F |
| **LB** (L1), **RB** (R1) | Q, E |
| Left trigger (L2), right trigger (R2) | R, T |
| **Start** (Options) | P |
| **Back** (Share) | Tab |
| Left stick click (L3), right stick click (R3) | Z, C |
| D-pad | arrow keys |
| Left stick | W, A, S, D or the arrow keys |
| Right stick | I, J, K, L |

The keyboard works when no controller is connected. You can change this under **Controls** in the settings menu.

To change a key, open the settings menu, choose **Controls**, pick the control, then press the new key.

## Settings menu

| | Controller | Keyboard and mouse |
|---|---|---|
| Open and close | **Back + Start** (Share + Options) | **F1** (**fn+F1** on a MacBook) or **Cmd+,** |
| Choose a section | up / down, then **A** | arrows, then Return, or the mouse |
| Choose a setting | up / down | arrows, or the mouse |
| Change it | left / right | arrows, or click the arrows |
| Go back | **B** | Esc |
| Jump to the sections | **LB** (L1) | Q |
| Jump to **Exit Game** and **Close Menu** | **RB** (R1) | E |

The game gets no input while the menu is open. The game does not pause: pause it first.

The choices rise from left to right; **Off** or the original stands first. Defaults are in **bold**.

| Section | Setting | Choices | What it does |
|---|---|---|---|
| Graphics | Display mode | Window, **Full Screen** | window or whole screen; Cmd+F switches too |
| Graphics | VSync | Off, **On** | shows a picture only when the screen is ready |
| Graphics | Resolution Scale | 1x (original), 2x, **3x**, 4x, 5x | draws the game with more detail; needs a restart |
| Graphics | Anti-Aliasing | **Original**, 2x, 4x | smoother edges; the Xbox 360 game has none; needs a restart |
| Graphics | Anisotropic Filtering | **Original**, 2x, 4x, 8x, 16x | sharper floors and walls seen at a slant |
| Graphics | Sharpening | **Off (Original)**, 25%, 50%, 75%, 100% | crisper outlines and small text |
| Graphics | Picture Look | **Original**, Warm, Cool, Classic, Vivid, Black and White | ready-made colors |
| Graphics | Brightness | -50 to +50, **+0** | lighter or darker |
| Graphics | Contrast | 50% to 150%, **100%** | difference between light and dark |
| Graphics | Gamma | 50% to 200%, **100%** | brightness of the middle tones |
| Graphics | Saturation | 0% to 200%, **100%** | how strong the colors are |
| Graphics | Warmth | -100 to +100, **+0** | towards blue or orange |
| Graphics | Frame Rate | **30 (Original)**, 60 | pictures a second in levels and menus; movies stay as they are |
| Graphics | Show FPS | **Off**, On | pictures a second, and the slowest one in milliseconds |
| Graphics | FPS Corner | **Top left**, Top right, Bottom left, Bottom right | where these numbers stand |
| Graphics | FPS Size | Small, **Medium**, Large | how big these numbers are |
| Sound | Master Volume | 0% to **100%** | volume of the whole game |
| Sound | Mute | **Off**, On | no sound; the volume you chose stays |
| Sound | Mute in Background | **Off**, On | silence while another app is in front |
| Controls | Test controller and keys | Start test | shows what the game receives; hold **B** or press Esc to end it |
| Controls | Vibration | Off, **On** | rumble of the controller |
| Controls | Stick Dead Zone | **Original**, 5% to 25% | ignores small stick movements |
| Controls | Trigger Dead Zone | **Original**, 5% to 25% | ignores the first bit of both triggers |
| Controls | Keyboard as Controller | Off, **Without a controller**, With the first controller, As one more controller | when the keyboard plays, and as which player |
| Controls | Keyboard keys | Reset to default | puts every key back to its default |
| Other | Game files, Saves, Logs | Open | opens the folder in Finder, behind the game |
| Other | About | - | the port's version, license and credits |
| Other | All settings | Reset to default | puts every setting and key back to its default |

## Picture and speed

**Resolution Scale** draws the game with more detail than the original. Above the best step for your display you gain little,
and a slower Mac can lose speed.

| Scale | Picture size |
|---|---|
| 1x (original) | 1280×720 |
| 2x | 2560×1440 |
| 3x | 3840×2160 |
| 4x | 5120×2880 |
| 5x | 6400×3600 |

Measured on a Mac with an M1 Pro, full screen, **Frame Rate** 60, courtyard of Hogwarts: 2x and 3x hold 60 pictures a second evenly; 4x, and
3x with 4x **Anti-Aliasing**, do not. In 17 minutes of play at 3x every full minute had 59.8 to 60 pictures a second. 5x is not tested.

**First start.** The installer prepares the game's graphics (shaders) from your disc: 2 to 4 of the 4 to 6 minutes that an installation took on a busy Mac with an M1 Pro.
So the first start is quick. After an update of macOS, or when the `cache/` folder is missing, the game prepares them again at its next start.
It shows "Preparing the graphics for this Mac" and a bar, does it once, and then starts.

## Saving and quitting

The game asks about autosave when you start a new game. **Continue Adventure** in the main menu loads your save. To quit,
choose **Exit Game** in the settings menu, press **Cmd+Q** or close the window. Progress after your last save is lost.

## Files and folders

The installer accepts a disc image (`.iso` or `.xiso`) or a folder with the disc's files. Before
installing you can change where the app, the game files, the saves and the logs go. **Stop** during the installation removes what was written.

Everything is in `~/Library/Application Support/Harry Potter and the Order of the Phoenix/`, unless you chose other places in the installer. In Finder:
**Go > Go to Folder**. The settings menu opens the game files, saves and logs too (**Other**).

| Folder | What is inside |
|---|---|
| `saves/` | your saves. Copy this folder to back them up. |
| `player/` | `settings.ini`, the choices of the settings menu |
| `game/` | the files from your disc |
| `logs/` | logs of the game and the installer |
| `cache/` | prepared graphics; made again when missing |
| `install.json`, `paths.ini` | where everything was installed. **Rebuild** and **Remove** need them: do not delete them |

## Update and remove

**Update:** download the new installer, open it and choose **Rebuild**. It does not ask for the disc again.
From version 0.1, run the new installer with your disc image instead. Saves and settings
stay. An installer of the same version shows **Reinstall** instead.

**Remove:** open the installer and choose **Remove**. Your saves and settings stay unless you tick **Also delete my saves and settings**.
If you had version 0.1, the `game/` folder (about 4.6 GB) stays after **Remove**, because this installer did not make it. Delete it by hand then, not before: the installed
game needs it.

After installing you can delete the `.dmg` file and the installer. Keep your disc image: a new installation needs it. Download the installer again to update or remove the
game.

**From version 0.1:** the new installer does not see the old install. Give it your disc image again, as the first time.
The first start of the game copies your saves, your settings and your keys. The old files stay where they are.

- Not copied: HDR, anti-aliasing, the choice of the scaling filter, and settings the port no longer has.
- If you changed a key in version 0.1, all your old keys are copied. If not, you get the new defaults, which differ from the old ones.
- The copy is tested with a save and settings of version 0.1.3. The old `save/` folder is not changed.

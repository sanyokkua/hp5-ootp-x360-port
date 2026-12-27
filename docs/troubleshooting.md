# Troubleshooting

## Installing

| Problem | What to do |
|---|---|
| macOS says the installer cannot be opened | Allow it once: see [macOS blocks the installer](#macos-blocks-the-installer) |
| macOS says the file is damaged | Delete it and download it again from [Releases](https://github.com/sanyokkua/hp5-ootp-x360-port/releases/latest) |
| Command Line Tools are missing | Open Terminal, type `xcode-select --install`, wait until it finishes, press **Try again** in the installer |
| The installer refuses your disc image | It must be a supported version: see "Supported discs" in the [game notes](games/hp5.md#supported-discs) |
| Not enough disk space | Free the amount the installer asks for. Part of it is needed only while installing |
| The installation stops with an error | Try once more. If it stops again, report it with the installer's log (below) |

### macOS blocks the installer

The installer is not checked by Apple, so macOS blocks it the first time. Do this only with a file from this project's
[Releases](https://github.com/sanyokkua/hp5-ootp-x360-port/releases/latest) page. The pictures are examples: your installer has another name. The steps are the same.

1. Open the installer once and close the message with **Done**.
2. Open **System Settings > Privacy & Security** and scroll down to **Security**. Click **Open Anyway** next to the installer's name.

   <img src="screenshots/macos/1-privacy-and-security.webp" width="480" alt="The Security section of Privacy & Security, with Open Anyway next to the blocked installer">

3. macOS asks once more. Click **Open Anyway**.

   <img src="screenshots/macos/2-open-anyway.webp" width="260" alt="macOS asks whether to open the installer, with the buttons Open Anyway and Done">

4. Confirm with Touch ID or your Mac password. The installer opens, and macOS does not ask for this copy again.

   <img src="screenshots/macos/3-touch-id-or-password.webp" width="260" alt="macOS asks for Touch ID or an administrator's password">

You do not need to change **Allow applications from**.

## Playing

| Problem | What to do |
|---|---|
| The game runs slowly | Lower **Resolution Scale** in the settings menu |
| The controller does nothing | Check it in the settings menu: **Controls > Test controller and keys** |
| The settings menu does not open with F1 | On a MacBook press **fn+F1**, or use **Cmd+,** |
| A setting made things worse | **Other > All settings > Reset to default** |
| "The game's files are not installed." | Open the installer and choose **Rebuild**, or choose your disc image again |

## Known issues

| What you see | When | What to do |
|---|---|---|
| The haze above the floor ends in straight steps | In the underpass, at every resolution | Nothing: the game draws its haze in flat sheets |
| Sirius is strongly green, hair and coat | In the second spell lesson, in the kitchen | Nothing: he stands close to the room's teal light |
| A thin line across the paper | In the autosave notice. Not known if the Xbox 360 shows it too | Nothing |
| The game goes on behind the settings menu | Always | Pause the game first |
| "Preparing the graphics for this Mac" at the start | After an update of macOS, or when the `cache/` folder is missing. The installer prepares the graphics (shaders) itself, so a normal first start does not show it | Wait until the bar is full; it is done once. In the installer the same work took 2 to 4 minutes on a busy Mac with an M1 Pro |
| 60 pictures a second are not even | At 4x, and at 3x with 4x Anti-Aliasing, in Hogwarts | Use 3x with Anti-Aliasing at Original |
| PAL and other discs are refused | Only the USA version is supported | Use a USA disc |

**Not tested:**

- the story after the first visit to the Gryffindor common room in Hogwarts (6 % of the game);
- Resolution Scale 5x;
- the game's speed at 60 pictures a second compared with 30;
- the effect of the dead zones, vibration switched off, two controllers at once, and unplugging a controller in play.

## Logs and reports

1. Write down what you did, what you expected and what happened.
2. Open the logs: settings menu, **Other > Logs**. The game's log is the newest file. The installer writes a file named
   `install-` with the date and time.
3. Open an [issue](https://github.com/sanyokkua/hp5-ootp-x360-port/issues) with the game, the port's version, your Mac, the macOS version, a
   screenshot and the log.

Read the log before you attach it: it can contain folder names of your Mac. Never attach game files.

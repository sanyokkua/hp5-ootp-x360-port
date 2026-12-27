# Changelog

## 0.2.0 (2026-12-26)

The port has a new base and draws with Metal. The graphics are prepared from your disc before you play, not while you play. **HDR Output**, **Upscaling** and some other settings are gone.

### Graphics

- Changed: the game draws with Metal. Vulkan and MoltenVK are removed.
- Improved: the graphics are prepared before you play, so objects no longer appear late the first time you see a place.
- Improved: **Resolution Scale** goes up to 5x (before: 3x). It starts at 3x.
- Improved: **Anti-Aliasing** draws the scene itself with more detail at the edges (2x or 4x). It is off until you choose it.

### Settings

- New: **Picture Look**, **Contrast**, **Gamma**, **Saturation** and **Warmth**.
- New: **FPS Corner** and **FPS Size** place the numbers of **Show FPS**.
- Changed: some settings have new names. **Internal Resolution** is now **Resolution Scale**, **Gameplay Frame Rate** is **Frame Rate**, **Performance Overlay** is **Show FPS**.
- Changed: **Show FPS** shows the pictures a second and the slowest picture of that second, in milliseconds.
- Changed: **Sharpening** is off until you choose it.
- Removed: **HDR Output**, **HDR Strength**, **Upscaling**, the 1.5x step of the resolution, **Mipmaps**, **Xbox 360 Display Gamma**, **Check for Updates** and **Save Bug Report**.

### Saves

- Improved: your saves of version 0.1 are copied at the first start.

### Installer

- New: a new installer.

### Technical

- Changed: the port has a new base, the porting kit's own Xbox 360 code.
- Changed: the project is now under the MIT license. Version 0.1 stays under GPL-3.0-or-later.

### Before you update

- **HDR Output**, **Upscaling** and the other settings under "Removed" are gone. If you need them, keep version 0.1.
- **Anti-Aliasing** starts at **Original**, whatever you chose before.

### How to update

- Open the new installer and choose your disc image again. It takes the place of version 0.1.
- At its first start the game copies your saves, settings and changed keys of version 0.1. The old files stay where they are.

### Good to know

- The keys are different from version 0.1, unless you had changed one. Then all your keys are copied.
- The new version uses the folder `game/` of version 0.1. Do not delete it while the game is installed. After **Remove** it stays, about 4.6 GB; then you can delete it by hand.

## 0.1.3 (2026-11-28)

- Updated the port's runtime to the latest version (from the Deathly Hallows - Part 2 port) for better stability. No
  visible changes in the game.

## 0.1.2 (2026-11-28)

- The picture now has the console's shape: it fills a 16:9 screen, without the thin bars at the sides.
- No long pause after a loading screen the first time a place is seen (some objects can appear a moment later instead).
- Updated the port's runtime and translation tools to the latest version (from the Deathly Hallows - Part 1 port) for
  better stability.

## 0.1.1 (2026-11-27)

- Updated the port's runtime to the latest version (from the Half-Blood Prince port) for better stability. No visible
  changes in the game.

## 0.1.0 (2026-11-26)

First release: the USA Xbox 360 disc of *Harry Potter and the Order of the Phoenix*, translated and built on your Mac by
the installer, from your own disc image. Played from a new game through the logos and movies, Little Whinging, the
dementors and the Patronus lesson, Grimmauld Place and into Hogwarts (the courtyard and the Gryffindor common room), with
saving and Continue.

- The game's own 30 fps, or 60 fps in levels and cutscenes (Settings > Display > Gameplay Frame Rate); the game moves at
  the same speed either way.
- Up to 3x the Xbox 360's resolution (2160p), anti-aliasing, upscaling (FSR 1), sharpening, anisotropic filtering, HDR on Macs
  with an HDR screen, a brightness setting and the console's display gamma.
- A settings menu over the game: Back + Start on a controller, F1 or Cmd+, on the keyboard. Every row says what it
  changes; all apply at once.
- Controllers that macOS knows (Xbox, PlayStation, MFi) and the keyboard.
- Fixed on the way: a crash on the swing in Little Whinging, scenes slowly turning white, yellow and red, rare one-frame
  "exploding" characters at 60 fps, and a thin light line along the top and left edges at 2x and 3x.
- Known limits: the later chapters (lessons, Dumbledore's Army, the Ministry) aren't played through yet; vibration is
  passed to the controller but no scene tested used it; HDR was tried only on a MacBook Pro's XDR screen.

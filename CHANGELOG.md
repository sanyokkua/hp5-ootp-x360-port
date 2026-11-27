# Changelog

What changed in each version of the Harry Potter and the Order of the Phoenix port, newest first. The game shows a
version's entry once, the first time that version starts (it is built into the game).

## v0.1.1 (2026-11-27)

Fixes found while porting *Harry Potter and the Half-Blood Prince* to the same runtime. Order of the Phoenix looks and
plays the same with them (checked from Little Whinging to Grimmauld Place at 30 and 60 fps); they guard against the
same faults showing up in scenes not played yet.

- No more risk of the game freezing when two of its threads wait for the same signal: the one waiting longest now gets
  it first, as on the console.
- Screen clears and copies drawn with their corners in either order now cover the whole picture (Half-Blood Prince
  showed old images through part of the screen).
- Objects drawn only in the right half of the screen are no longer lost (Half-Blood Prince's models blinked out and
  showed the sky through).

## v0.1.0 (2026-11-26)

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

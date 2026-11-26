# Changelog

What changed in each version of the Harry Potter and the Order of the Phoenix port, newest first. The game shows a
version's entry once, the first time that version starts (it is built into the game).

## v0.0.1 (unreleased)

The start of the port: the SpeedBreaker Xbox 360 runtime (from the NFS: Undercover port) with every NFS game hook taken
out, set up for *Harry Potter and the Order of the Phoenix* (Xbox 360, USA, title 45410819).

- New game `SB_GAME=hp5`: recompiled code from `ppc-hp5/` (`config/hp5/hp5.toml`), the game interface as no-op stubs
  (`runtime/game/hp5/`), the installer's file list for the USA disc, its own import stubs.
- Player folder `~/Library/Application Support/Harry Potter and the Order of the Phoenix/`; the settings overlay in gold
  and purple.
- Removed: NFS: Most Wanted, Carbon, ProStreet and Undercover support (their hooks, configs, manifests, region table,
  iOS, SteamOS and Windows packaging, and their tests).
- Not playable yet: boot work has not started.
- Mac installer, as in the other ports: a DMG with no game code (`tools/make_dmg.sh`) whose installer copies and
  checks your USA disc's files into the player folder, recompiles `default.xex` with XenonRecomp (its output checked
  against the tested one), compiles it with Apple's Command Line Tools and puts the app in Applications (about a minute
  on an M1 Pro). XenonRecomp (with this project's patches) and extract-xiso are vendored in `thirdparty/`: nothing is
  cloned to build.
- Settings menu: every row now explains what it changes and that it applies at once; rows that did nothing in this
  game are gone (Aspect Ratio, HDR Format, HDR Paper White, Asynchronous Shaders, the Wheel page), and the Controls
  page names Xbox controls instead of NFS actions (docs/PORTING.md, "Settings overlay audit").
- Little Whinging no longer turns yellow, red and white, nor the Patronus tutorial white: a clear the game draws at
  4x MSAA and half pitch now also clears the 1x scene in the same EDRAM.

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
- Little Whinging no longer turns yellow, red and white, nor the Patronus tutorial white: a clear the game draws at
  4x MSAA and half pitch now also clears the 1x scene in the same EDRAM.

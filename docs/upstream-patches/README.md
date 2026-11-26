# Where the runtime and the recompiler come from

Everything this port is built from is in this repository; nothing is cloned at build time. This page records where each
vendored part came from, so the credit and the history stay with it.

## The runtime (`runtime/`, `recomp/`, `scripts/`, `tests/`)

The SpeedBreaker runtime by **project(u) and the SpeedBreaker contributors** (GPL-3.0-or-later):

1. **SpeedBreaker: Carbon v0.1.3** ([SpeedBreakerProject/speedbreaker-carbon](https://github.com/SpeedBreakerProject/speedbreaker-carbon),
   `276cf59`, 2026-11-08): the runtime for NFS: Most Wanted and Carbon on Xbox 360 (HLE kernel and XAM, partly adapted from
   hedge-dev's Unleashed Recompiled; the Xenos GPU translated to SPIR-V on MoltenVK, with Xenia's GPU headers; XMA through
   FFmpeg; SDL3 input; the Dear ImGui settings menu; crash, hang and bug reports; Mac, Windows, SteamOS and iOS packaging).
2. **The NFS: ProStreet and NFS: Undercover ports** ([sanyokkua/speedbreaker-undercover](https://github.com/sanyokkua/speedbreaker-undercover)
   at `80dc528`, 2026-11-18): that tree with ProStreet's and Undercover's game hooks and the runtime and renderer fixes they
   needed (dynamic textures and vertex ranges, depth clears at other EDRAM bases, more instructions).
3. **This port's first commit** (`c5d84ce`, 2026-11-26) is a copy of that tree with the NFS games taken out: one game,
   `SB_GAME=hp5`; every `#if` on an NFS game resolved with `unifdef` to the side with no game address; the NFS hooks, configs,
   manifests, import stubs and region table removed, as were iOS, SteamOS and Windows packaging (the runtime's Windows
   platform layer, `runtime/platform/win32`, stays as SpeedBreaker has it, unbuilt here). [`docs/PORTING.md`](../PORTING.md)
   section 0 lists what was removed and why; section 2 lists the NFS hooks, by fingerprint, for anyone porting another game.

What this port changed afterwards (the Order of the Phoenix hooks in `runtime/game/hp5/`, the renderer and kernel fixes,
the 60 fps option, the settings menu audit, the installer kit) is in this repository's history and in `docs/PORTING.md`.
Runtime fixes that are not specific to this game (the drawn-clear propagation, the write watch's neighbouring pages, the
half-pixel edge snap, the kernel imports) are candidates for the NFS ports.

## The recompiler (`thirdparty/XenonRecomp`)

[hedge-dev/XenonRecomp](https://github.com/hedge-dev/XenonRecomp) (MIT) at `ddd128bcca99fe8bfbb99bea583c972351fa6ace`
(main, 2025), with its submodules' sources (fmt, libmspack, SIMDe, tiny-AES-c, TinySHA1, toml++, xxHash and the binutils
PowerPC disassembler) without their tests and docs, and the patches in [`patches/xenonrecomp/`](../../patches/xenonrecomp)
applied in order:

| Patch | From | What it does |
|---|---|---|
| 0001 | SpeedBreaker | Instructions NFS: Most Wanted uses (summary-overflow branches, `cror`/`crorc`, `mulhd`, VMX shifts and packs, ...) |
| 0002 | SpeedBreaker | arm64: the FPCR write operand widened to 64 bits (garbage in FPCR's reserved bits) |
| 0003 | SpeedBreaker | `secondary_entries`: functions entered in the middle of another (MSVC shared bodies) |
| 0004 | SpeedBreaker | Jump tables index with the low 32 bits of the register, as the console's `cmplwi`/`lwzx` do |
| 0005 | SpeedBreaker | `sync`, `lwsync` and `eieio` emit fences (ARM64 reorders; they were no-ops) |
| 0006 | SpeedBreaker | `vpkd3d128`: every pack type and merge, with Xenia's semantics |
| 0007 | SpeedBreaker | `vcmpbfp(128)` and `vupkd3d128` implemented (Xenia's semantics) |
| 0008 | SpeedBreaker | `mftb`: a 49.875 MHz guest timebase instead of the host's counter |
| 0009 | SpeedBreaker | NFS: Carbon's instructions (`eqv`, `dcbst`, `bdnzt`, `mfctr`); problems that dropped code are fatal |
| 0010 | NFS: ProStreet port | `vcmpgtuw(.)`, `vpkuwus`, `vslo` |
| 0011 | NFS: Undercover port | `vpkuwus128`; `data_ranges` (data inside a code section); no 405 multiply-accumulate on Xenon |
| 0012 | this port | `invalid_instructions` inside a function: no code, no fatal error (OotP's `0x000000CC` debug trap) |
| 0013 | this port | Basic-compressed XEX: the image is sized from the security info's image size (the blocks can end early) |
| 0014 | this port | A `b`/`bl`/`bc` to an address that starts no function is fatal (it was a comment and a dropped call: the crash on the swing in Little Whinging); stale `ppc_recomp.N.cpp` files are removed |

`scripts/setup_tools.sh` copies it to `tools/XenonRecomp` and builds it for development; `tools/make_dmg.sh` builds the
kit's copy with Apple's clang. Patches 0012-0014 are general fixes, candidates for the NFS ports and for upstream.

## FFmpeg (`patches/ffmpeg`)

FFmpeg 7.1.1 as released (`https://ffmpeg.org/releases/ffmpeg-7.1.1.tar.xz`, SHA-256 `733984395e0d...03b1`, downloaded by
`scripts/setup_tools.sh` and `scripts/macos/build_deps.sh` and checked against that hash) with SpeedBreaker's
`0001-xma-single-stream-no-holdback.patch`, configured as a decoder-only static build by `scripts/build_ffmpeg_xma.sh`.
Each release's `Harry-Potter-Order-of-the-Phoenix-<version>-third-party-source.tar.xz` holds all three, with libmspack
(`tools/make_source_archive.sh`).

## extract-xiso (`thirdparty/extract-xiso`)

[XboxDev/extract-xiso](https://github.com/XboxDev/extract-xiso) release 2.7.1 (BSD-style, by in and the XboxDev
maintainers), unchanged: developers use it to unpack their disc image into `game-hp5/files`. The installer doesn't ship
it; it reads the disc image with its own `mac/xiso.py`.

## The installer (`installer/`, `mac/`, `tools/`, `tests/dmg_no_game_code.sh`)

Written for this port after the series' Xbox ports ([NFS Underground 2](https://github.com/sanyokkua/nfsu2-xbox-port),
[Goblet of Fire](https://github.com/sanyokkua/hp4-gof-xbox-port)), whose installer model, kit builder, build, import and
icon scripts adapt LeoDeadware's [NFSU2Deadware](https://github.com/LeoDeadware/NFSU2Deadware) (MIT,
`LICENSES/MIT-NFSU2Deadware.txt`). `mac/icon/squircle.swift` is the Goblet of Fire port's.

## References read, no code taken

- [steph2cx/simpsons-recomp](https://github.com/steph2cx/simpsons-recomp): *The Simpsons Game* (EA, 2007) on XenonRecomp,
  Apple Silicon: the traps to expect from an EA game of that year (frame-counted menus, Havok's step, textures and mips).
- [Xenia](https://github.com/xenia-project/xenia): the kernel's and the GPU's behaviour, the XEX and XDBF formats
  (`mac/icon/xex_title_image.py`).

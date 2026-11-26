# OotP port log

Harry Potter and the Order of the Phoenix (Xbox 360, USA, title 45410819), step by step: the decisions and what went wrong.

**Current state:** 0.0.1, unreleased. Boots through the menus and movies into the first chapter (section 3).

## 0. The import (from speedbreaker-undercover)

This tree began as a copy of `speedbreaker-undercover` (the NFS: Undercover port on the SpeedBreaker runtime: HLE kernel,
Xenos GPU translated to SPIR-V on MoltenVK, XMA through FFmpeg, SDL3, the ImGui overlay, disc import). The first commit
already has NFS removed:

- **One game:** `SB_GAME=hp5` (CMake), `SB_GAME_HP5=1` (C++). No NFS macro (`SB_GAME_CARBON`, `_PROSTREET`, `_UNDERCOVER`,
  `_MW`) is defined or tested anywhere: every `#if` chain on them was resolved with `unifdef`, taking the path that has no
  game address in it (the NFS "off" side: Language, Smooth Motion, Cooler Colors and Shadow Resolution hidden; Carbon's HDR
  grade patch, mirror scaling and Auto budget gone; Undercover's dynamic-buffer tunings back to the defaults).
- **Identity:** `runtime/game/game_info.h`, `user/paths.h` (player folder
  `~/Library/Application Support/Harry Potter and the Order of the Phoenix/`), `install/placement.h`, `ui/theme.h` (gold
  `#F5C542` strokes, purple `#8A5CF5` fills), the Windows exe name `HP5-OotP.exe`, `scripts/macos/make_app.py`. The Mac
  executable inside the build stays `SpeedBreaker` (renaming the CMake target touches every script and test; not worth it
  yet).
- **Installer manifest:** `runtime/install/manifest_hp5.inc` from `scripts/gen_install_manifest.py game-hp5/files`: the seven
  game files (data, data2, data3, movies, movies2, music `.big` and `default.xex`), 4,838,362,561 bytes; the console's
  `$SystemUpdate` folder is left out.
- **Imports:** `scripts/gen_import_stubs.py` writes `runtime/kernel/import_stubs_hp5.cpp` (299 function imports in
  `ppc-hp5/`: 195 implemented, 93 stubbed in the shared `import_stubs.cpp`, 11 in the hp5 file).
- **Removed:** the NFS hooks (`runtime/game/*.cpp`, `game/carbon|prostreet|undercover/`, `debug/d3d_waits.cpp`,
  `apu/ea_cpu_budget.*`, MW's timeline hooks), the NFS configs, manifests and import stubs, the PAL (Spanish) region table and
  its scripts, iOS, SteamOS and Windows packaging, the NFS READMEs and changelogs, and the tests that only checked those.
  The runtime's region layer (`runtime/region/`) stays as a single-release (USA) layer.
- **Still NFS-shaped (inert):** the renderer's heuristics for a 1600-pitch depth target (NFS's sun shadow map) stay, at 1x;
  environment variables keep their `NFSMW_` names (`NFSMW_GAME_DIR`, `NFSMW_DUMP_FRAMES`, ...).

## 1. Engine survey

From `game-hp5/survey/xexsurvey.txt` and the disc (verified 2026-11-26):

- **XEX:** `.text` `0x82110000`–`0x826EB9C4` (6 MB; Undercover's was 15 MB), entry `0x8258A060`, `.pdata` present,
  312 imports (299 functions, 13 data).
- **Engine:** EA UK's in-house stack, the same package family as the Goblet of Fire Xbox port: `eauk_shadercore`,
  `eauk_lion`, `eauk_renderframework`, `eauk_gameframework`; `RenderWare::EventHandler` messaging; `rw::core` file system
  (`BigHandler`); `rw::audio::core`; RealCore 6.27.01; Tb audio (`TbMapStreamer`, `TbSoundManager`, as in PoA and GoF);
  Havok; `EA::Jobs`; HP's "Trinity" framework (`HPTrinityCore`). No RenderWare Graphics scene graph.
- **PDB path:** `z:\phoenix\code\release_x360\game\built\x360\hp_unity_f.pdb`.
- **Disc:** BIGF archives. `data.big`, `data2.big`, `data3.big`: `.rpk` packages (a RefPack-like `0x15FB` header, then
  `STRM`/`AGRP`/`GHDR`/`ASET` chunks) and `.sdt` speech. `movies.big`, `movies2.big`: 55 VP6 movies. `music.big`:
  `hog_music_stream.mus`.

## 2. NFS hooks disabled for OotP (to find again by fingerprint)

Every hook below replaced a recompiled function or read guest memory at an NFS game's address, so none can run here. Their
interface (`runtime/game/*.h`) is answered by `runtime/game/hp5/game_stubs.cpp` with the "off" value. The NFS source is in
the `speedbreaker-undercover` repository (`runtime/game/undercover/`, `prostreet/`, `carbon/` and `game/*.cpp`).

| Hook (Undercover file, address) | What it did in NFS | Likely in OotP? |
|---|---|---|
| `xapi_threads.cpp`, GetExitCodeThread `sub_82D5BCA8` | XAPI code linked into the game reads the KTHREAD (SignalState, exit status at +0x140); the runtime's handles are host objects, so threads looked alive forever (ProStreet's black screen after the intro). Answered from the runtime's thread state. | Yes: XDK library code. Fingerprint: 24 instructions, 0x74 bytes, ObReferenceObjectByHandle(ExThreadObjectType). |
| `d3d_waits.cpp`, GPU hang check `sub_8291BAC8`, fence wait `sub_8291AB18` | Back-off sleeps (`cpu/gpu_wait_backoff.h`) instead of spinning a core; wait logging (`NFSMW_LOG_D3D_WAIT`). | Yes: D3D library code. The hang check is the only function with `cmplwi cr6,r11,5000`; counter pointer at device +10896, last issued +10908. |
| `d3d_resolve.cpp`, D3DDevice_Resolve `sub_82935280` | Skipped a resolve whose source surface (device +0x3098 + 4n, depth +0x30A8) was null: two guest threads raced on the depth-stencil surface (a crash about one boot in 40). | Maybe: D3D library code; only needed if two threads share the device. |
| `frame_time.cpp`, quantiser `sub_8262F438`, world `sub_8279DFF0`, mid-asm `GameFrameTime`, `WorldStepCount`, `WorldNoStep` | Game time in whole vblanks (each vblank one world step), and the `[perf]` frame stats. | Engine-specific (EA Black Box); OotP's main loop to be found. |
| `ultrawide.cpp`, mid-asm `UltrawideProjection` (view setup), `UltrawideFrontEnd`, mirror `sub_82741E58` | Hor+/Vert+ (Fill Screen): scaled the projection's P[0][0]/P[1][1] and the HUD matrix. | Engine-specific: find OotP's projection setup. |
| `apu/ea_cpu_budget.cpp`, `sub_829AA130` | EA SND's mixer expelled voices when a mix ran over its CPU budget on a host; kept them. | Only if OotP uses EA SND (it has Tb/rw::audio: check). |
| `language.cpp` (stub in Undercover; MW had a table and boot call) | Settings > Game > Language. | Later. |
| `movie_pacing.cpp` (MW/Carbon: XMV player) | Movie frame timing for the presenter. | No XMV: OotP's movies are VP6. |
| `split_screen.cpp` (Carbon: FEDatabase by address) | Two-player split screen. | No. |
| `cover_callers.cpp` (MW/Carbon: ePoly writer) | `NFSMW_LOG_COVERS` diagnostics. | No. |
| `hfr.cpp`, `hfr_diag.cpp`, `hfr_writeset.cpp` (MW) | Smooth Motion: in-between pictures from the frame, render entry and world stepper. | No. |
| MW only: `glare.cpp`, `light_trails.cpp`, `render_queue.cpp`, `debug/d3d_waits.cpp` (`sub_825A5B20`), `debug/timeline.cpp` (`sub_82597498` wait, `sub_82593A58` present), `hid/input.cpp` world steps (`0x82A2CB6C`), the PAL table (`region/pal_es_addresses.inc`) | Sun glare fit, nitrous trails, render queue, GPU waits, the timeline's game marks, scripted input at world steps, the PAL release. | No (game logic), except the timeline marks: OotP's present and wait functions. |
| Carbon only (in `gpu/renderer.cpp`): HDR grade shader `0xe1db6ca59e1163be`, mirror (pitch 320) scaling | HDR highlights and a sharper rear-view mirror. | No. |

Mid-asm hooks are declared in the config TOML; `config/hp5/hp5.toml` must not name any of the NFS ones (the runtime no
longer defines them, so the link would fail).

## 3. Boot and first chapter

**Crash on the swing at Little Whinging (fixed).** After the intro movie the first chapter loaded and the game crashed
every run at 106.5 s (5027 frames): SIGSEGV at guest `0x1_0000_0000` in `sub_825380C8`, `lhz r11,0(r11)` with
`r11 = 0xFFFFFFFF` read from its own stack slot `140(r1)`. That slot is filled from `112(r1)`, field 16 of an out-struct
that a virtual call (`[12(r4)]` vtable +32, `sub_8253DEB8`) fills. A temporary hook logged the target: `sub_8253DEB8`
loads `this+44` and tail-calls (`b`) `0x825201C8`, which writes the struct. The generated code had
`// ERROR 825201C8` there and returned: XenonRecomp drops a branch to an address that starts no function, so the struct
was never written and `112(r1)` held a stale -1.

Why no function at `0x825201C8`: it is a leaf with a jump table and no `.pdata`; `survey/leaf_switch_bounds.py` walks back
from the table to the last padding word and so started its bounds at `0x825201C0`, a two-instruction function
(`add r3,r3,r4; blr`) just before it. `0x825201C8` is reached only by `b` from 12 accessors, so no `bl` target or data
reference marked it. A second case, `b 0x825A0660` from `sub_825A0640`, was dropped the same way.

Fix, in general form:
- **XenonRecomp 0014:** a `b`/`bl`/`bc` to an address that starts no function is FATAL (it was only a comment), and the
  run deletes `ppc_recomp.N.cpp` files beyond the ones it wrote (six stale files from an earlier run were still in
  `ppc-hp5/`, compiled by the CMake glob).
- **`survey/find_entry_points.py`:** direct branches from one function into the middle of another are entry candidates
  too (kept when entry-like, as before): adds `0x825201C8` and `0x825A0660` to `secondary_entries`. 0 FATAL, 0 `ERROR`
  markers.
- `scripts/dis.sh` printed the words after an undecodable one (padding) at the wrong addresses; it now prints them as
  `.long` and keeps the addresses right.

How it was found: the crash report's guest `lr` and host offset, the generated C++ of the function, then a one-off
`PPC_FUNC(sub_825380C8)` hook printing the vtable target, then grepping the output for `// ERROR`.

## 4. Renderer: Direct3D's 4x MSAA clear rectangle (yellow, red and white scenes)

Symptom: from the first gameplay shot at Little Whinging (~96 s) the picture brightened frame by frame until grass, sky and
clothes were flat white with yellow and red rims; the Patronus tutorial was almost all white; a jagged line ran along
the horizon. The swing cutscene and menus were fine.

Cause: the game (Xbox 360 Direct3D) clears its 1280x736 scene (1x, EDRAM pitch 1280, colour at base 0, depth at 736)
with one draw: a rectangle at **4x MSAA and pitch 640** (640x368 pixels of 2x2 samples: the same EDRAM tiles), no
blending, depth ALWAYS and written, stencil REPLACE (draw log: `init 00030088 surf 0a020280 bl0 00010001 dctl 00008777`).
The renderer keeps each EDRAM layout (base, format, pitch) as an image of its own, so the clear filled the pitch-640
image and never reached the scene's colour and depth. Depth is reversed (GEQUAL): it only grew, moving geometry failed
the test against old frames and old pixels stayed, and the four additive bloom passes (`bl0 07060101`) added onto them
every frame, to saturation per channel (blue first: yellow, then green: red, then white).

Evidence: no float or 7e3 targets anywhere (every colour target is format 0, 8_8_8_8); the shader constants and the
colour-grade vertex colours did not change as it brightened; skipping the post draws left trails of earlier frames; and
a test that also cleared the pitch-1280 colour and depth at that draw gave a normal picture (and the houses on the
horizon instead of the jagged line).

Fix (general, `gpu/draw_clear.h`, `renderer.cpp` `PropagateDrawClear`): a draw that is a clear (rectangle list, pixel
shader with no texture or kill, no alpha test, unblended full-mask colour, and/or depth ALWAYS + write; stencil when
ALWAYS + REPLACE with all bits) also fills every other target at the same EDRAM base and format whose tile rows are its
rows (same tiles per row after MSAA), over the tiles the rectangle covered, by a scaled nearest blit of what it wrote
(one value: exact). Targets remember the MSAA of their last draw. ProStreet's `ClearOverlappedDepth` covers resolve
clears at other bases; this covers drawn clears at the same base. Log: `draw clear at base 0 (pitch 640, msaa 2) also
clears the colour target at pitch 1280 (msaa 0)`. Test: `tests/draw_clear_test.cpp`.

Debugging aids used (not committed): a drawlog line with the pixel shader constants and first vertices, and skipping
draws by shader hash or blend control. A small standalone translator driver (`shader_translator.cpp` + `xenos/ucode.cpp`)
turns `NFSMW_DUMP_SHADERS` microcode into GLSL for reading.

## 5. Release kit (the installer DMG)

The first Xbox 360 port on the series' installer model (PORTING_DOCS/release-and-installer.md): the DMG holds no game
code; the player's Mac recompiles and compiles the game from their own disc.

**Make it:** `scripts/macos/build_deps.sh build/deps` (once: SDL3, Vulkan loader, glslang, SPIRV-Tools, FFmpeg-XMA for
macOS 15), then `tools/make_dmg.sh` (refuses uncommitted kit sources). It builds:
- `build/kit-xenonrecomp`: XenonRecomp from `thirdparty/XenonRecomp` with Apple's clang, arm64, macOS 15;
- `build/kit`: the release build, **Apple's clang from the Command Line Tools** for the runtime and the recompiled code
  alike (the player's compiler; Homebrew LLVM stays the dev compiler), against `build/deps`;
- the kit (`tools/kit.py`) in `<Installer>.app/Contents/Resources/kit`: `bin/XenonRecomp`, `recomp/` (the TOMLs,
  `ppc_context.h`, `ppc.sha256` = the SHA-256 of each of the 173 files XenonRecomp makes from the USA `default.xex`),
  `include/` (SIMDe and `runtime/cpu`'s three force-includes), `lib/` (the runtime's 99 objects, 5 static libraries
  with FFmpeg-XMA's, `link.txt`, `cflags.txt`, read from build/kit's Ninja commands), `app/` (make_app.py's bundle of
  build/kit with `Contents/MacOS/SpeedBreaker` taken out: Frameworks, MoltenVK, icon, licences, Info.plist),
  `manifest_hp5.inc`; plus `mac/` (import_disc.py, xiso.py, build_game.sh, assemble_app.sh) and the licences;
- `build/dmg/Harry-Potter-Order-of-the-Phoenix-<version>.dmg` (13 MB) + `.sha256`, then `tests/dmg_no_game_code.sh`.

**Installer flow** (`installer/install.sh`; test switches `HP5_IMPORT_ISO`, `HP5_INSTALL_DIR`, `HP5_NO_UI=1`,
`HP5_BUILD_JOBS`): CLT check → choose the ISO → `mac/import_disc.py` (xiso.py finds the XGD2 game partition at
0xFD90000; default.xex first, SHA-256 checked, title ID 45410819 tells "another edition" from "another game"; then the
manifest's 7 files, hashed while copied; the `.nfsmw-install` marker the game's own installer writes, so
`FindGameInstall` takes the folder and the in-app installer never runs) → `mac/build_game.sh` (XenonRecomp in a work
folder laid out like the repo, output checked against `ppc.sha256`; `xargs -P` = performance cores; `libtool -static`
into `libNfsmwRecompLib.a` as CMake does, so the runtime's functions replace recompiled ones exactly as in the dev
build; link with link.txt) → `mac/assemble_app.sh` (the kit's app + the program, ad-hoc signed) → `/Applications`.

**Measured** (M1 Pro, 8 performance cores, the ISO in the page cache, another game running): clean install 58-69 s
(disc import a few seconds, XenonRecomp 4 s, compile of 170 files ~50 s, link 4 s). The program's `__text` is the
size of build/kit's and has the same symbols. `scripts/macos/check_app.py` on the installed app: PASS (minos 15.0,
only @rpath and system libraries, codesign strict, no import newer than 15.0). The game itself was not started by
this test.

**Traps found:**
- Apple's clang passes `-O3` on to the linker: a link without it laid the code out differently and 63 KB larger.
  link.txt keeps the build's `-O3`.
- `strip -S` on the runtime's objects changed the linked code's layout; the release build has no debug info and maps
  its paths to `.`, so the objects go in as built (the DMG test checks for the builder's home path).
- tools/kit.py's XenonRecomp output was identical, file for file, to the dev tree's (Homebrew-clang XenonRecomp), so
  `ppc.sha256` holds for both.

**DMG test** (`tests/dmg_no_game_code.sh`): disc names (`*.xex`, `*.big`, `$SystemUpdate`, ...), recompiled-code names,
the game app's program; `sub_8XXXXXXX` names > 50 in a file (the runtime refers to game functions by address: the most
in the kit is 1); SHA-256 of the manifest's disc files and of every file in `ppc.sha256`; 1024 64-byte windows of the
*decrypted* `.text` from `game-hp5/survey/image.bin` (PE in the loaded image: sections by virtual address). Proved to
fail with a 16 KB slice of `.text` (3 windows), a renamed `ppc_recomp.5.cpp` (325 names, hash) and `ppc_config.h`.

**Self-contained:** `thirdparty/XenonRecomp` (15 MB: hedge-dev's ddd128b + `patches/xenonrecomp/0001-0014` applied,
submodule sources without tests and docs) and `thirdparty/extract-xiso`; `scripts/setup_tools.sh` copies/builds them
instead of cloning. Still downloaded at build time (pinned SHA-256, not cloned): FFmpeg 7.1.1 and the Khronos/SDL
source archives of `build_deps.sh`, and Xenia's instruction tests (dev only, through gh).

## 6. Next

1. Build and boot with `NFSMW_GAME_DIR=$PWD/game-hp5/files`; fix boot blockers one log line at a time
   (`NFSMW_STUB_CONTINUE=1` to go past unimplemented imports).
2. Find `GetExitCodeThread` and the D3D hang check by their fingerprints first (section 2): both broke boots in ProStreet
   and Undercover.

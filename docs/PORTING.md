# OotP port log

Harry Potter and the Order of the Phoenix (Xbox 360, USA, title 45410819), step by step: the decisions and what went wrong.

**Current state:** 0.1.0 prepared for release (2026-11-26, section 10). Plays from a new game through Little Whinging,
the Patronus lesson and Grimmauld Place into Hogwarts, with saving and Continue; 30 or 60 fps. Open items: section 11.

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
  program is `hpootp` since 0.1.0 (`OUTPUT_NAME`; the CMake target keeps the runtime's name `SpeedBreaker`).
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
  build/kit with `Contents/MacOS/hpootp` taken out: Frameworks, MoltenVK, licences, Info.plist; no icon),
  `manifest_hp5.inc`; plus `mac/` (import_disc.py, xiso.py, build_game.sh, assemble_app.sh) and the licences;
- `build/dmg/Harry-Potter-Order-of-the-Phoenix-<version>.dmg` (13 MB) + `.sha256`, then `tests/dmg_no_game_code.sh`.

**Installer flow** (`installer/install.sh`; test switches `HP5_IMPORT_ISO`, `HP5_INSTALL_DIR`, `HP5_NO_UI=1`,
`HP5_BUILD_JOBS`): CLT check → choose the ISO → `mac/import_disc.py` (xiso.py finds the XGD2 game partition at
0xFD90000; default.xex first, SHA-256 checked, title ID 45410819 tells "another edition" from "another game"; then the
manifest's 7 files, hashed while copied; the `.nfsmw-install` marker the game's own installer writes, so
`FindGameInstall` takes the folder and the in-app installer never runs) → `mac/build_game.sh` (XenonRecomp in a work
folder laid out like the repo, output checked against `ppc.sha256`; `xargs -P` = performance cores; `libtool -static`
into `libNfsmwRecompLib.a` as CMake does, so the runtime's functions replace recompiled ones exactly as in the dev
build; link with link.txt) → `mac/make_icon.sh` (the icon from the game's title image: the XEX2 resource list,
optional header 0x2FF, names the XDBF; the image is AES-128-CBC with the retail key's session key, `/usr/bin/openssl`
decrypts it, then basic decompression; XDBF namespace 2, id 0x8000 is a 64x64 PNG; the HP ports' squircle) →
`mac/assemble_app.sh` (the kit's app + the program + the icon, ad-hoc signed) → `/Applications`.

**Measured** (M1 Pro, 8 performance cores, the ISO in the page cache, another game running): clean install 58-69 s
(disc import a few seconds, XenonRecomp 4 s, compile of 170 files ~50 s, link 4 s). The program's `__text` is the
size of build/kit's and has the same symbols. `scripts/macos/check_app.py` on the installed app: PASS (minos 15.0,
only @rpath and system libraries, codesign strict, no import newer than 15.0). The game itself was first started
from a kit install for 0.1.0 (section 10).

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

## 6. 60 fps (Settings > Display > Gameplay Frame Rate)

Levels and in-engine cutscenes ran at a steady 30.0 fps, menus and VP6 movies at 60. Found statically, then measured.

**The engine's clock** (main thread: `sub_8234F668` loops on `sub_82358FA0`, which calls the scheduler `sub_8236A1D0`):
- Real time T from GetTickCount (`sub_8258B2C8`: KeTimeStampBundle +16, ms), 48.16 fixed point, gap clamped to 100 ms.
  Clocks at `0x828E7470`: +0 T, +8 picture clock R, +16 world clock L.
- **The world steps at a fixed 20 Hz**: when L <= T, L += `[0x828E7468]` = 50 ms (the 20.0 passed to the clock init
  `sub_8236A0E8`), one step a call, L snapped to T when behind. The listener (`0x82729578`, vtable `0x820CB2B4`) slot 0
  (`sub_823587D0`) sends iMsgGSCRunningPreTick / GSCRunningTick / GSCRunningPostTick. Every game system takes dt from that
  step (22 sites: `(int + frac/65536) * 0.001`); game time `[0x828E73EC]` (1/3000 s ticks, `sub_823698E8`) too.
- **Havok** is stepped once a world step with the same 50 ms: `sub_824176C8` -> hkWorld step `sub_82514078`. The world is
  made in `sub_82417970` (hkWorldCinfo ctor `sub_826410F8`: tau 0.6, damping 1.0, expectedMinPsiDeltaTime 1/30;
  setupSolverInfo(6); collision tolerance 0.05). Nothing in it depends on the picture rate.
- **Pictures**: when R + `[0x828E7460]` <= L, R += that step (pulled up to the step before L when behind), the drawn game
  time is interpolated between the last two world steps (`sub_82369748`), and slot 1 (`sub_82358B80`) draws and presents
  (`sub_82359120` -> DoRender -> `sub_824040D0`). Picture step = vblanks-a-picture `[0x827F40FC]` / refresh `[0x8278A318]`
  (60.0) * 1000 ms.

**The 30 fps lock**: `[0x827F40FC]` = 2 (vsync byte `[0x8274D96E]` = 1), set at boot by `sub_823585F8`. The VP6 movie
player sets it to 1 (`sub_823781C0`, except movies named `OCC_*`) and puts it back after (`sub_82378780`): that is why
menus and movies are 60. `sub_824040D0` turns it into D3D's present interval (2 -> TWO, else ONE) with
SetRenderState_PresentInterval `sub_82594318` (device +13444); D3D's swap scheduler `sub_825A70F8` (called from the
interrupt path, interval in bits 8-11 of its argument) targets "last flip vblank + interval" and the vblank handler
`sub_825A6F48` (device +16396 vblank count, swap queue +16420/+16548/+16552) flips. The runtime does not force any pacing:
`VdSwap` ignores the interval; the guest's own D3D does it on the runtime's 60 Hz vblank interrupts.

**Frame-counted systems checked**: the present counter `[0x8286C8D0]` is only written; the GSC tick counter
`[0x8286C720]` counts world steps (20 Hz either way); the loading screen skips its first 5 pictures (vtable slot 2:
83 ms at 60 instead of 167, harmless). The Trinity sequencer syncs cutscenes to audio (`TrinitySequencer::adjustTimeScale`).
Not checked one by one: what DoRender's handlers do per call (particles, Apt UI) — the measurements below found no change
in speed.

**Change** (`runtime/game/hp5/frame_time.cpp`, setting `video.gameplay_frame_rate`, `NFSMW_GAMEPLAY_FPS`, default 30):
- `sub_82594318` hook: interval TWO -> ONE when 60 is chosen;
- `sub_8236A1D0` wrapper: while `[0x827F40FC]` is 2, the picture step is set to one vblank (computed as the game does,
  so 30 gives the game's own value bit for bit; logged `[frame time] level pictures every N vblank(s)`). A movie's 1 is
  left alone. Live: takes effect on the next picture.
- With Settings > Frame Rate at 30 (guest vblank every other refresh) both hooks also take interval ONE and a two-vblank
  step: 30 fps with the right picture step (before, the levels would have run at 15).
- `[perf]` "world:" now counts pictures, those with no world step since the last (1 of 3 at 30, 2 of 3 at 60) and with
  2+; `FrameClockMs` is R.

**Measured** (save at Grimmauld, `12:START,36:START,40:START,50:DOWN,52:A,56:A,60:A,66-130/3:A`, one dump a second):
- 30: `[perf] 30.0 fps | world: 120 frames, 40 without a step`; 60: `59.0 fps | 120 frames, 79-80 without a step`
  through the Grimmauld cutscene and the levitation tutorial (59.0 is the [perf] window; menus show 58.1 in both runs).
- Game speed: the same scene changes at the same wall time in both runs (fades at 57.1/60.7/89.5 s at 30 against
  57.3/61.4/89.7 s at 60; the Grimmauld cutscene 26.7 s against 26.2 s, 1 s sampling); the tutorial frames match second by
  second; a levitated chair moves and lands normally at 60.
- A first 60 run stopped at the title (Press START): the scripted START taps landed before the title was ready, as
  happened to the first 30 run (it started a new game instead). Script timing, not the change.

**Not verified** (needs a play-test): lip sync and subtitles against speech at 60, walking feel (the tutorial locks the
stick to the spell), Apt menus inside levels (pause menu), duels and Havok-heavy scenes, camera smoothness (is every
object interpolated, or do some move at 20 Hz?).

## 7. Settings overlay audit

Every row of the in-game settings menu (SpeedBreaker's, `runtime/user/settings.cpp` + `runtime/ui/settings_menu.cpp`)
traced to its consumer and tried in the dev build on 2026-11-26 (MacBook Pro M1 Pro, built-in XDR display, window
1280x720 points). Each run sets one row by its environment variable in a throwaway HOME; evidence is the presented
frame (`NFSMW_CHECK_PRESENT_SEC`: after post-processing, unlike `NFSMW_DUMP_FRAMES`), log lines and measurements.
Menu screen: the main menu (static from ~46 s). 3D scene: the user's Hogwarts save, Gryffindor common room (static
camera from ~85 s). Evidence (scaled PNGs and the logs of
each run, named A00-D03 below) stayed in the session's scratch folder: it shows the game, so it is not committed.

**Found first:** the help under the rows printed only the Controls page's descriptions, so no other row explained
itself. It now shows every row's description (up to three lines) above the state line (ENV, restart, HDR in use).

| Row | Verdict | Evidence |
|---|---|---|
| Fullscreen | kept | `SDL_SetWindowFullscreen` from the setting (`presenter.cpp`); the user's screenshots show it working |
| V-Sync | kept | `[video] present mode FIFO (V-Sync on)` vs `IMMEDIATE (V-Sync off)` (A11); fps unchanged (the guest's vblank paces the game) |
| Frame Rate | kept | main menu `[perf]` 60.0 at 60 vs 30.0 at 30 throughout (A00 vs A10) |
| Gameplay Frame Rate | kept | common room `[perf]` 30.0 vs 60.0, `world: 120 frames, 40/80 without a step` (B01 vs B06); the main menu also goes 30 -> 60 (D02); section 6 |
| Aspect Ratio | **removed** | Fill Screen needs NFS's view hooks (`game::HooksActive()` is false here): on a 16:10 window both choices present the same 16:9 picture with bars, mean abs diff 0.037 = run-to-run noise 0.039 (A08 vs A09, `ev/aspect-1610-fill_vs_169.png`). `FrameRegion` now sizes Auto and the labels for that 16:9 picture |
| Brightness | kept | main menu mean luma 89.4 / 115.3 / 140.6 at -5 / 0 / +5; tone log `128->95.7 / 126.6 / 154.6` (`ev/brightness-m5_0_p5.png`) |
| Xbox 360 Display Gamma | kept | Off: no tone pass, luma 115.3 -> 117.5, mean abs diff 2.4 (A03, `ev/display-gamma-on_off.png`). Small: the game's ramp #2 is near identity (64->58, 128->127) |
| HDR Output | kept | `swapchain: HDR (R16G16B16A16_SFLOAT, extended linear sRGB)`, `EDR headroom 2.64 (peak 2.00x of HDR Strength 2x)` (A12) |
| HDR Strength | kept | 4x: `EDR headroom 4.70 (peak 4.00x of HDR Strength 4x)` (C03) vs 2.00x |
| HDR Format | **removed** | Works (`HDR10 ST2084, up to 200 nits`, A14), but on a Mac Auto already picks Extended Linear on an HDR screen and HDR10 is the same picture encoded for macOS to map back into EDR (menu frame: max 1.44x paper white either way) |
| HDR Paper White | **removed** | HDR10 only (`up to 800 nits` at 400, A15); goes with HDR Format |
| Anti-Aliasing | kept | `post-processing: no anti-aliasing` (A04); menu mean abs diff 1.2; AA costs 0.83-0.94 ms GPU (`NFSMW_GPU_TIMING`) (`ev/aa-on_off-crop.png`) |
| Upscaling | kept | logs `upscaling: bilinear / bicubic / FSR 1, 1280x736 -> 2504x1440`; at 1x, edge energy bilinear 25.0, bicubic 26.4, FSR 1 26.2 (`NFSMW_UPSCALE_COMPARE`, C02, `ev/upscaling-1x-*.png`). At Auto (2x) the picture is shrunk and FSR 1 falls back to bicubic (logged) |
| Sharpening | kept | at 1x bicubic edge energy 26.1 / 26.4 / 27.0 at 0 / 0.3 / 1 (C02); none with bilinear (log) |
| Anisotropic Filtering | kept | `[renderer] anisotropic filtering: 1x / 4x (Auto) / 16x`; distant floor edge energy 30.4 off vs 32.3 at 4x and 16x (B02, B01, B03, `ev/floor-aniso-off_4x_16x_mipsoff.png`) |
| Mipmaps | kept | Off: floor edge energy 33.1 vs 32.3 (grain on carpet and tapestry, B04, same PNG) |
| Internal Resolution | kept | `internal resolution 1x1 (1280x720)` vs `2x2 (2560x1440, auto)`; floor edge energy 25.3 vs 32.3 (B07, `ev/internal-res-1x_vs_auto2x.png`) |
| Master Volume | kept | `[audio] gain 0.2500 (volume 50%)` (A17): SDL stream gain, volume squared |
| Mute | kept | from settings.toml: `gain 0.0000 (volume 100%, muted)` (C01). (`NFSMW_MUTE=1` opens no device at all) |
| Mute in Background | kept | focus lost / gained: `gain 0.0000 (... muted in the background)` then `gain 0.2500` (A17) |
| Stick Deadzone | kept | virtual pad LX 0.10 -> game 712 at 8%, 0 at 20%; 0.30 -> 7835 / 4095 (C04, C05) |
| Trigger Deadzone | kept | RT 0.05 -> game 8 at 2%, 0 at 10%; 0.20 -> 47 / 28 (C04, C05) |
| Vibration | kept | code only: the game calls `XamInputSetState` (2 sites), `hid/input.cpp` passes it on or stops it; no rumble came up in the tested scenes |
| Controls (24 rows) | kept, reworded | `hid/key_map.h` reads them every frame; NFS wording ("Gas", "Brake and reverse", "Steer") replaced by the Xbox control's name: the game's own button roles weren't confirmed from its data |
| Asynchronous Shaders | **removed** (stays On) | 0 draws skipped (`[pipelines]` lines) On or Off over 2 min of play with an empty pipeline cache: pipelines are built behind loading screens, where it waits anyway (B01, B05) |
| Performance Overlay | kept | `ev/perf-overlay-crop.png` (A16) |
| Save Bug Report | kept | zip with README, system.txt, settings.toml, this session's log, screenshot (D01); home paths written as `~` (paths outside HOME, such as the game folder in a dev run, stay) |
| Wheel page | **removed** | NFS steering wheel; the page no longer shows |
| About text | fixed | "Not affiliated with Warner Bros., Electronic Arts or Microsoft" (was "Electronic Arts or Valve") |

Removed rows are hidden and forced to their defaults (`hidden`/`forced` in the table, `tests/settings_offered_test.cpp`),
so an old settings.toml keeps its values without effect. Every shown row's description ends with "Applies
immediately." (all are live); the test checks that and that no description keeps NFS wording. Menu after the change:
`ev/overlay-pages-after.png` (D01), `ev/overlay-final-*.png` (D03).

## 8. Renderer: one-frame vertex explosions (the write watch's open host pages)

Symptom (play-test at 60 fps, 3x): once or twice an hour, for one frame, a character near the camera (Harry) turned into
huge streaks radiating from one point. The owner's 9-minute recording has one (scanned with ffmpeg at 160x100: one
frame that differs from both neighbours while they agree, score 23; movie flashes score 2-8).

Cause: the write watch (`kernel/write_watch.cpp`) keeps the GPU's ordering where the guest reuses memory early (fences
are published when the command processor reaches them, before the Mac GPU has run the draws): pages a recorded draw
reads are write-protected, and a CPU store waits for that submission. Protection is per host page (16 KB on Apple, four
guest pages). A store to one guest page whose neighbour still had a pending GPU read **opened the whole host page until
the next Rearm** (a command-processor submit): the guest's later stores to the neighbour went unseen while the GPU
still had to read it. OotP's vertex buffers sit next to CPU-written data, so a draw sometimes read half-rewritten
vertex data.

Evidence (`NFSMW_GUARD_RACE=1`, new: hashes each guest page with a GPU read pending when its host page is opened, and
again at the Rearm; `NFSMW_GLITCH_WATCH=1`, new: a 32x18 luma grid of every presented frame, logging frames that differ
from both neighbours). Same save and walk script (common room, 60 fps, 3x, ~18,000 frames):
- before: 1,579 guest pages changed while their GPU read was still pending (414 frames with vertex data), and 11
  gameplay glitches (scores 6-47, one or two frames); **every one** within two frames of a vertex race (chance
  alignment ~1e-8);
- after: 0 vertex races, 0 gameplay glitches (only the loading-screen flash both runs have), 53.8 fps against 52.7,
  guard stalls unchanged (0.06 a frame, 0.65 ms).

Fix (`WaitForNeighbours`): before a store opens a host page, it waits for the GPU reads of the page's other guest pages
(not texture untiles: those are already waited for and compared by the snapshot code; not GPU writes: their rule is
unchanged); under the lock it checks again (the command processor may have guarded one meanwhile). Each wait is bounded
like an untile wait (100 ms, at most 4 rounds; the storing thread may hold what the command processor needs before it
submits), after which the page opens as before. `BeforeHostWrite` (file reads into guest memory) waits the same way.
`NFSMW_GUARD_NEIGHBOURS=0` restores the old behaviour (A/B). `tests/write_watch_test.cpp` now expects the wait (its
cases fail with `NFSMW_GUARD_NEIGHBOURS=0`).

Not the cause (checked): `SB_GUEST_TSO` is on for `ppc-hp5`; shader constants (also `LOAD_ALU_CONSTANT`) are copied
when the command processor reads them; small and dynamic vertex ranges are copied into the ring.

Left: untile reads of textures next to CPU-written data still change while open (~1,000 in the run); the snapshot
compare marks them and the texture reloads, nothing visible was found.

Why only at 60 fps: the same run at 30 fps with the old behaviour (`NFSMW_GUARD_NEIGHBOURS=0`, ~11,000 frames) had
vertex races in 4 frames (414 at 60) and no glitch: at 30 the GPU is done long before the guest rewrites the
neighbouring memory. The bug is older than the 60 fps option (every SpeedBreaker port on Apple has 16 KB pages); 60 fps
made the window ~100 times more likely.

## 9. Renderer: a line along the top and left at 2x/3x (half-pixel edges)

Symptom: a 1-pixel light line along the top and left edges of black screens (the fade before a load or the pause
menu) at internal resolution 3x; at 1x none.

Cause: the game draws its full-screen passes (composite, bloom, fades) as quads from Direct3D 9 x/y 0 to the target's
size, with D3D 9 pixel centres (`PA_SU_VTX_CNTL` pix_center 0; the renderer adds 0.5 to every position). On the
console's 1x rasteriser column 0's centre lies on the quad's left edge and is drawn. At a scale s the host pixels of
column 0 whose centres lie left of the guest centre fall outside: one host column at 3x, two host rows at 3.346 (Fill
Screen's taller y scale). Those pixels kept what was there before, so every pass left the same stale strip, and the
1x copy of the front buffer showed it too (black frame: row 0 mean 89.9 of 255, row 1 13.4, column 0 40.9; the
loading picture: row 0 74.5 against row 1 130.8). Not the presenter: the line is already in the guest front buffer
(`NFSMW_DUMP_FRAMES`). The draw log (now with the viewport, pixel centres and, with `NFSMW_DRAW_LOG_VERTICES=1`, the
first vertex words) shows the final pass at clip -1..1 through a 640/640, -368/368 viewport: D3D 0..1280 x 0..736.

Fix (`gpu/edge_snap.h`, the vertex shader epilogue): at a scale above 1 with D3D 9 centres, a screen-space vertex
(w = 1) lying on the target's left or top edge (D3D 0, within 1/16 pixel) moves onto the edge (D3D -0.5), as the 1x
rasteriser covers that column and row. A quad that already starts at -0.5, 3D vertices and 1x are unchanged; the
interior's sampling moves by at most half a guest pixel at the very edge. `NFSMW_EDGE_SNAP=0` turns it off. Trap hit on
the way: a `vec2` after `uint constRing` in the push constants is aligned to 8 bytes (offset 120), not 116 as in the C++
struct; the first build read garbage and the line stayed. `tests/edge_snap_test.cpp` checks the coverage at 1.5x-4x and
the declaration.

After (same save and frames): black frame row 0 / column 0 0.0; loading picture row 0 140.3, row 1 141.1, column 0
116.2, column 1 116.7, at 3x; at 2x row 0 140.4 against row 1 141.2, black frames 0.0.

## 10. Release 0.1.0 (prepared 2026-11-26)

Made as the series' releases are (the porting docs' release checklist), with the SpeedBreaker approach fitted to the
series' layout:

- **Version:** `VERSION` (0.1.0) is read by `CMakeLists.txt`, `tools/make_dmg.sh` and the kit; CHANGELOG v0.1.0 is the
  in-game "What's new" note.
- **Program and icon:** the Mac program is `Contents/MacOS/hpootp`. SpeedBreaker's icon is gone: the installer makes the
  icon from the title image in the player's own `default.xex` (section 5); the DMG test fails on any `.icns`.
- **Names:** crash, hang and bug reports, the `[build]` log line and `settings.toml` name the game, "(SpeedBreaker
  runtime)"; About keeps SpeedBreaker's copyright. Bundle id `io.github.sanyokkua.hp5ootp`, category adventure games.
- **Removed:** `CMakePresets.json` (Windows), `scripts/bench.sh` (NFS race), `test_suspend.sh` (iOS),
  `verify_settings.py` (NFS race phases), `survey/region_map.py` (MW PAL), SpeedBreaker's `make_icon.py`/`AppIcon.png`.
  The runtime's Windows and iOS platform layers stay as SpeedBreaker has them (not built here).
- **Licences:** NOTICE, THIRD_PARTY_NOTICES.md and `LICENSES/` for everything vendored or shipped (NFSU2Deadware's MIT
  and extract-xiso's licence added); provenance in `docs/upstream-patches/README.md`. The LGPL parts (FFmpeg-XMA,
  libmspack) ship as libraries linked on the player's Mac, and `tools/make_source_archive.sh` (run by make_dmg) writes
  `Harry-Potter-Order-of-the-Phoenix-<version>-third-party-source.tar.xz` to publish next to the DMG, as the
  SpeedBreaker releases do.
- **Checks:** `tools/smoke.sh` (new: 60 s, START, F1, three presented frames, the last not black), ctest,
  `tests/dmg_no_game_code.sh`, `tools/publish_check.sh`, a headless clean install from the mounted DMG in a throwaway HOME
  (`HP5_NO_UI=1 HP5_IMPORT_ISO=... HP5_INSTALL_DIR=...`), `scripts/macos/check_app.py` on the installed app, then the
  installed app started from its player folder with a Continue save (results below).
- **Screenshots** (`docs/screenshots/`): presented frames (`NFSMW_CHECK_PRESENT_SEC`) of scripted dev runs at the default
  settings in throwaway HOMEs (2560x1440, the 28-px side bars cropped, 1600 wide, `cwebp -q 82`).
- `swapchain_use_test` is a timing stress test: it can fail under `ctest -j6` or more and passes alone and at `-j3`.

**Results** (M1 Pro, 2026-11-26): DMG 12 MB (+ an 11 MB LGPL source archive); `dmg_no_game_code` PASS (718 files,
181 known hashes, 1024 code windows; at most 2 `sub_8` names in a file); `publish_check` PASS; `smoke.sh` OK; ctest 81/81
(at `-j3`). Clean install from the mounted DMG: **57 s** (disc import and check of 4.6 GB, XenonRecomp, 170 files
compiled with Apple clang 21 at 8 jobs, link, icon); `check_app.py` PASS. **First launch of a kit-built program**
(the installed app from its player folder, throwaway HOME, the owner's Hogwarts save): title, main menu, Continue, the
Gryffindor common room, sound on the built-in speakers, 30.0 fps; again with Gameplay Frame Rate 60: 60.0 fps, "world:
120 frames, 80 without a step"; no crash or hang report in either 150 s run. The owner's DualShock 4 was paired but not
connected, so the controller path was not exercised by this run (the dev runs had it connected).

## 11. Open

- The later chapters (lessons, Dumbledore's Army, the Ministry) are not played yet.
- At 60 fps: lip sync, duels, Havok-heavy scenes and camera smoothness unchecked (section 6).
- Vibration: passed on to the controller, but no tested scene asked for it.
- ~~The front buffer is 1280x736 and is shown whole (28-px bars at the sides).~~ Since 0.1.2 it is shown at the console
  scaler's output shape, 1280x720 (section 14).
- Backport candidates for the NFS Xbox 360 ports: XenonRecomp 0012-0014, the drawn-clear propagation (section 4), the
  write watch's neighbouring pages (section 8), the edge snap (section 9).

## 12. Backports from Half-Blood Prince (2026-11-27)

Two runtime-wide fixes from `hp6-hbp-x360-port` (its commits "Wait order: a release goes to the threads already waiting"
and "Rectangle lists with the right angle at v1"), applied unchanged; HBP's EndTiling guard (`game/hp6/`) is not.
- **Wait order** (`kernel/wait_queue.h`, `dispatcher.h/.cpp`, `tests/dispatcher_fifo_test.cpp`): a semaphore's count or
  an auto-reset event's signal goes to the threads already waiting, oldest first, as the NT kernel hands it over inside
  the release; before, the releasing thread could take it back (HBP's boot hang).
- **Rectangle lists** (`gpu/rect_list.h`, the vertex shader's expansion, `draw_clear.h` `EdramBounds`,
  `PropagateDrawClear`; `tests/rect_list_test.cpp`, `draw_clear_test.cpp`): either corner order (right angle at v0 or
  v1) covers the rectangle, and a drawn clear is cut to the EDRAM the console's could reach. OotP's clears use v0.

**Checked** (M1 Pro): ctest 83/83 at `-j3`. Scripted runs in throwaway HOMEs, the build before and after, presented
frames at 20/46/80/100/120/140/155 s: Continue from the Grimmauld save (title, main menu, the Grimmauld cutscene, the
levitation tutorial) and a new game (logos, Little Whinging, the swing, the underpass, the dementors). Same scenes, no new
artefacts, 30.0 fps, no crash or hang report; differences are timing only (one run reached the cut into the underpass at
140 s; captures every 1-3 s from 130 to 150 s match in both builds, the cut included).

**Third fix, predicated tiles** (HBP commit "Draw predicated draws of every tile in the untiled tile";
`gpu/tile_predicate.h`, the predicate check in `command_processor.cpp`, `renderer::DrawsEveryTile`,
`tests/tile_predicate_test.cpp`): where the renderer draws predicated tiling untiled, a scene draw whose bin mask
selects only a later tile runs in tile 0 (HBP gave each draw the mask of the tiles it touches; right-half-only draws
were never drawn). **OotP is not affected:** a temporary log of every predicated packet (mask, select, opcode) over the
Grimmauld Continue run and the new-game run into the Little Whinging underpass (about 300 s, menus, cutscenes and
gameplay) saw only mask `0xffffffff` with select `0xffffffff` (DRAW_INDX x1.19 M, 0x3c x39 k, 0x36 x13 k), all run: OotP
predicates nothing per tile. Backported anyway (the rule only adds draws a mask would have skipped).

## 13. Release 0.1.1 (2026-11-27)

The three Half-Blood Prince fixes (section 12); VERSION 0.1.1, CHANGELOG in player words, README.
- ctest 84/84 at `-j3` (M1 Pro).
- A/B, the 0.1.0 tree with the first two fixes against the one with all three, Grimmauld Continue at 30 and at 60 fps
  (`NFSMW_GAMEPLAY_FPS=60`), frames at 20-155 s: same scenes, no artefacts, differences are fade timing only. 30.0 fps;
  at 60 both builds dipped to 40-55 fps in the same stretch of the tutorial while another port's game ran on the same
  GPU (GPU busy 16-25 ms in both): not a difference between the builds, not measured alone.
- `tools/make_dmg.sh` (52 s): `Harry-Potter-Order-of-the-Phoenix-0.1.1.dmg`, 12.5 MB, SHA-256 a228383f...b3b0e0, and the
  LGPL source archive (10.6 MB); `bash tests/dmg_no_game_code.sh` PASS (718 files, 181 known hashes, 1024 code windows;
  at most 2 recompiled names in a file); `tools/smoke.sh 60 build/kit/runtime/hpootp` OK (v0.1.1 2e2fae9);
  `tools/publish_check.sh` PASS (1436 files).
- Clean install from the mounted DMG (throwaway HOME, `HP5_NO_UI=1 HP5_IMPORT_ISO=... HP5_INSTALL_DIR=...`): **83 s**
  while other ports' builds ran (disc import and check, XenonRecomp, compile, link, icon); `check_app.py` on the
  installed app PASS. The installed app started from its player folder with the Grimmauld save, Continue, 120 s:
  `[build]` v0.1.1 (2e2fae9), sound on the built-in speakers, the Grimmauld scene (Harry, Sirius, Ginny at the family
  tree) at 30.0 fps in play (the title and menus at 60), no crash or hang report.
- Published 2026-11-27 as `v0.1.1` (short release notes: only what changed for the player).

## 14. Backports from Deathly Hallows - Part 1 (2026-11-28)

The DH1 port (hp7-dh-part1-x360-port, forked from the HBP port) found runtime-wide bugs. They were applied to HBP
first (hp6-hbp-x360-port `docs/PORTING.md` §9, same patches), then cherry-picked here onto a branch `dh1-backports` with
their unit tests; all applied without a conflict. Evidence for each fix: the DH1 repository's `docs/PORTING.md` §4-§15.

| DH1 commit | Fix | Here |
|---|---|---|
| 1b28dc5 | XenonRecomp: `bdzlr`/`bdnzlr` don't end a function (DH1's patch 0019) | **applied as patch 0015** (numbers here run on from 0014; HBP's 0015 `vnor` and DH1's 0016-0018 are for code OotP doesn't have: it recompiles with 0 fatal problems without them). The same CRT `memset`, see below |
| b6ffad8 | `NtSuspendThread`/`NtResumeThread` write the previous suspend count; `KeInitializeDpc` | applied (both thread calls imported; `KeInitializeDpc` isn't: compiled, unused) |
| b54a94a | XNotify listeners are waitable | applied. Its `MmQueryStatistics` change **skipped**: OotP doesn't import `MmQueryStatistics` |
| 3e82355 | `XamContentGetCreator`/`GetDeviceState` complete their XOVERLAPPED | applied (both imported; Continue works before and after) |
| bf4ede4 | bounded pipeline waits after a loading screen | applied. First start (fresh HOME), Continue into the common room: 0.1.1's longest frame 650 ms (a full pipeline wait), now 117 ms, with 3,395 draws skipped over 14 frames while their pipelines compiled |
| 49b35d8, 9ea94d1, 668b407 | XMA through XAudio's MMIO registers (`cpu/guest_mmio.h`; the kit ships it) | applied, **not used**: OotP uses no XMA at all (RW audio, software mix; `NFSMW_XMA_STATS`: 0 calls, 0 register kicks in 335 s) |
| 61045db | `NFSMW_LOG_PREDICATE`, `NFSMW_TILE_PREDICATE` | applied (logging) |
| 134744e | tfetch filter overrides | applied; **none in OotP** (temporary probe, 320 s: 0) |
| d5eb51a | the front buffer at the display scaler's shape (`gpu/scaler.h`) | applied; **visible**: OotP sets the scaler to source 1280x736, output 1280x720 (`[video] display scaler: ...`), so its 1280x736 buffer is now shown at 16:9 (2560x1440 filled) instead of whole with 28-px side bars (section 11's open item: the game itself programs the console's scaler to fit the 736 rows into 720) |
| f8de0e3 | pixel parameter generation (`gpu/param_gen.h`) | applied; **no OotP shader uses it** (probe: 0) |
| 3751179, 27ac923 | pipeline warm-up (`pipelines.list`), the pipeline cache loaded on its own thread | applied; second start: `[warmup] 56 shaders, 101 pipelines compiled in 0.0 s`, 0 draws skipped (0.1.1 also skipped none on a second start) |
| 0059f36, 8fa32f0 | dispatcher: a change wakes only the threads waiting on that object | applied |
| 87d2702 | skip repeated resolves; whole-cover resolves | applied; OotP: 0 repeats, 64 scaled slots a frame not filled (written whole), 23 stores into textures written whole |
| 66cc5b5 | provisional occlusion END reports | applied; **no effect**: no occlusion queries in the tested scenes |
| bdc2866 | a depth-only rectangle clear with alpha test on is a clear | applied; **none in OotP** (probe: 0) |

Not taken (DH1 only): survey/identity/hooks, keyboard layout, `XGetGameRegion`, the frame-rate and cutscene hooks,
XenonRecomp 0016-0018, and patch 0020 (faster code with a per-game TSO list: a separate step).

**The recompiled `memset` (patch 0015).** OotP's CRT `memset` is `sub_82564170` (454 call sites), the same code as DH1's
and HBP's, ending in `stb; bdzlr; stb; bdzlr; stb; blr`; XenonAnalyse cut it after the first `bdzlr` (two orphan
fragments `sub_82564200`/`sub_82564208`), so a `memset` whose length ends 2 or 3 bytes past a word left the last 1-2
bytes unset. Recompiled with the fix (`tools/XenonRecomp` patched and rebuilt): 0 fatal, 0 errors, 43,130 functions (2
fewer); a function-by-function diff of the generated C changes exactly `sub_82564170` (now whole) and drops the two
fragments. No OotP symptom had been traced to it.

**Checks** (M1 Pro, other agents' work running; each A/B run started at load < 8):
- ctest 94/94 at `-j3`; `tests/run_instr_tests.sh` 395, 0 failed.
- A/B against the 0.1.1 tree (built from `main` with its own generated code), the owner's common-room save, Continue
  script `12:START,36:START,40:START,50:DOWN,52:A,56:A,60:A,66-130/3:A`, frames at 60/120/170 s: the same pictures but
  for the side bars (above). 30 fps: 30.00 in play in all four runs. 60 fps, three alternating pairs: 0.1.1 60.00 /
  60.00 / 60.00, now 60.00 / 59.46 (one dip to 52 at load 7) / 60.00. Audio alive in every run.
- A 335 s run (logos, menus, Continue, the common room): 30.0 fps in play, no crash or hang report.

## 15. Release 0.1.2 (prepared 2026-11-28)

The DH1 backports (section 14); VERSION 0.1.2, CHANGELOG in player words (the picture's shape and the shorter pause
after a loading screen are the visible changes), README.
- `tools/make_dmg.sh` (77 s): `Harry-Potter-Order-of-the-Phoenix-0.1.2.dmg`, 12.5 MB, SHA-256 013cfe80...55e35d, and the
  LGPL source archive (11 MB, 419e485f...aa013cb); `tests/dmg_no_game_code.sh` PASS (720 files, 180 known hashes, 1024
  code windows; at most 2 recompiled names in a file). The kit ships `cpu/guest_mmio.h` (DH1 668b407).
  `tools/publish_check.sh` PASS (1458 files).
- Clean install from the mounted DMG in a throwaway HOME (`HP5_NO_UI=1 HP5_IMPORT_ISO=... HP5_INSTALL_DIR=...`): 58 s.
  The installed app from its player folder with the common-room save, Continue, 140 s: `[build]` v0.1.2 (f0769d8), the
  common room at 30.0 fps filling the 16:9 frame, no hang or crash report. Install deleted after.

## 16. Backports from Deathly Hallows - Part 2 (2026-11-28)

Taken: XAM `XamShowMessageBoxUIEx` / `XamShowKeyboardUI` answered instead of stubs that end the game, and
`XamUserGetSigninState` signs in user 0 only (OotP imports all three; not called in these runs; the autosave prompt
behaves the same with the old answer); the GPU diagnostics (`NFSMW_DUMP_SHADERS`, `NFSMW_LOG_PS_TEXTURES`,
`NFSMW_GPU_EXP` 32/64/128); untouched pages of a scaled resolve left unfilled (`NFSMW_RESOLVE_UNTOUCHED`): latent here,
0 such pages a frame at 2x (paired `NFSMW_AB=8`: 8.6 / 8.85 ms, noise). **Not taken: plain vertex shaders**
(`NFSMW_VS_PLAIN`, DH2 `a458192`): paired `NFSMW_AB=4` at 2x in Little Whinging (~200 draws) 9.1 / 9.1 ms, 24 of 66
window pairs faster with it: no gain (slower in DH1 and HBP). Runs: new game (`12:START,36:START,40:START,50:A,60:DOWN,
62:A,66-260/3:A`: autosave Yes, the intro, the underpass) 2 x 260 s and 175 s at 2x/60, no crash, no new log lines;
the underpass at 150 s looks the same.

## 17. Overlay audit (2026-11-28)

Every row the overlay shows (47: Display 8, Graphics 6, Audio 3, Input 3, Controls 24, Advanced 3) re-checked on the
dev build after the DH2 backports (M1 Pro, built-in 120 Hz screen, 2560x1440 window, throwaway HOME, the owner's
common-room save copied in; other agents' games ran at the same time, load average 12-30). Rows were changed live
through the overlay (`NFSMW_UI_KEYS`: F1, arrows, E for the next page, Shot) or by environment variable at launch.
Picture rows: the game's own pause menu over the common room (Start, then F1), where the 3D scene stands still; each
change is compared with the shot before it over the pixels left of the panel that are identical in all six baseline
shots of that visit (96.5% of them; two baselines: 0.00% differ). Under the menu alone the common-room cutscene keeps
animating (a moving portrait), so that scene wasn't used.

| Row | How verified | Evidence | Verdict |
|---|---|---|---|
| Fullscreen | `NFSMW_FULLSCREEN=1` | `screen 1728x1117 (fullscreen)`, swapchain 3456x2104 against 2560x1440 | works |
| V-Sync | `NFSMW_VSYNC=0` | `present mode IMMEDIATE (V-Sync off)` against `FIFO (V-Sync on)` | works |
| Frame Rate | `NFSMW_FRAME_RATE` x `NFSMW_GAMEPLAY_FPS` in the common room | 30/30: 30.0 fps; 60/60: 60.0 (54-60 under load); 30/60: 30.0. It caps the rate: at 30 the game's 60 is held to 30, the game's own 30 stays 30 (not 15). Auto (drops to 30 when hot) not provoked | works |
| Gameplay Frame Rate | same runs | 60.0 fps (world 120 frames, 80 without a step) against 30.0 (40 without a step) | works; "Needs Frame Rate at 60" is right here (Frame Rate is shown) |
| Brightness | live 0 -> +5 -> 0 | tone line `128->154.6` at +5; luma 8.1 -> 18.1 (PSNR 27.4 dB), back to 0: identical | works |
| Xbox 360 Display Gamma | live On -> Off -> On | luma 8.1 -> 11.0 (38.2 dB), `the game's ramp #2` (64->58.3) | works (small, as its help says) |
| HDR Output | `NFSMW_HDR=1` | `HDR: Auto chose Extended Linear`, `swapchain: HDR (R16G16B16A16_SFLOAT, extended linear sRGB ...)` | works (needs an EDR display with headroom) |
| HDR Strength | `NFSMW_HDR_STRENGTH=4x` | the display gave `up to 1.00x` headroom in this run, so no visible change; section 7 measured `peak 4.00x of HDR Strength 4x` | kept, unproven on this screen today |
| Anti-Aliasing | live Off | 1.38% of the stable pixels change (56.4 dB) | works |
| Upscaling | live Bilinear | `upscaling: bilinear, 2560x1472 -> 2560x1440`; 6.97% change | works |
| Sharpening | live 0.30 -> 0.55 | 1.62% change (70.3 dB) | works |
| Anisotropic Filtering | live Auto -> Off | 18.3% change (57.8 dB) | works |
| Mipmaps | live Off, On | `mipmaps off: 51 textures dropped`; 22.2% change; On again restores | works |
| Internal Resolution | live Auto -> 1x -> Auto | `2x2 -> 1x1 (1280x720, setting)`, 56.8% change; Auto again: identical to before | works |
| Master Volume | live 100 -> 95 -> 100 % | `[audio] gain 0.9025 (volume 95%)`, `gain 1.0000` | works |
| Mute | live On, Off | `gain 0.0000 (volume 100%, muted)`, then `gain 1.0000` | works |
| Mute in Background | live On, `FocusLost` / `FocusGained` | `gain 0.0000 (... muted in the background)`, `gain 1.0000` on focus | works |
| Stick Deadzone | `NFSMW_VIRTUAL_PAD`, `NFSMW_INPUT_LOG` | 8%: LX 0.05 -> game 0, 0.20 -> 4273; 25%: 0.20 -> 0, 0.40 -> 6553 | works |
| Trigger Deadzone | same | 2%: RT 0.01 -> 0, 0.10 -> 21; 15%: 0.10 -> 0, 0.30 -> 45 | works |
| Vibration | virtual pad in the common room (walk, triggers, A) | OotP sent no rumble in this scene (all `low 0, high 0`); the same runtime path passes the game's rumble to the pad, and Off sends 0, in HBP and DH1 today | kept; OotP's own rumble unproven |
| Controls (24 rows) | not run live | the key map is generic and unit tested (`key_map_test`, `key_names_test`); scripted key events don't change SDL's keyboard state | kept, not run live |
| Performance Overlay | live On, menu closed | box top left: `30 fps 33.3 ms`, CPU render, GPU | works |
| Save Bug Report | live | `[bugreport] saved .../hp5-ootp-bug-report-v0.1.2-...zip`: README, system.txt, settings.toml, the log, a screenshot | works |
| Check for Updates | live (GitHub) | `[update] up to date: running v0.1.2, the latest release is v0.1.2`; dialog "You're up to date (v0.1.2)" | works |

Hidden already (unchanged): Language, Smooth Motion, Cooler Colors, Shadow Resolution, Aspect Ratio, HDR Format, HDR
Paper White, Asynchronous Shaders, Screen Resolution (iOS only), the wheel page. Descriptions read against OotP: none
needed a change (Gameplay Frame Rate's "Needs Frame Rate at 60" names a row this build shows and is true: 30/60 gave
30). Nothing changed in the code.

## 18. Release 0.1.3 (prepared 2026-11-28)

The DH2 backports and the overlay audit; VERSION 0.1.3, CHANGELOG in player words, README (c44cbd9).
- `tools/make_dmg.sh` (237 s, under other agents' load): `Harry-Potter-Order-of-the-Phoenix-0.1.3.dmg`, 12.5 MB, SHA-256 7e4e2e3e...2f57d0, and the
  LGPL source archive (11 MB, bbbd7ba2...b88e68). `tests/dmg_no_game_code.sh` PASS (720 files, 180 known hashes,
  1024 code windows). `tools/publish_check.sh` PASS. ctest: all pass (`guest_time_test` and `swapchain_use_test`
  failed once under `-j6` with a load average of ~15 and pass when run alone).
- Clean install from the mounted DMG in a throwaway HOME (`HP5_NO_UI=1 HP5_IMPORT_ISO=... HP5_INSTALL_DIR=...`):
  132 s. The installed app from its player folder with the common-room save, Continue, 140 s: `[build]` v0.1.3 (c44cbd9), the common room at 30.0 fps, no hang or crash report.
  Install deleted after. Not pushed, not tagged.

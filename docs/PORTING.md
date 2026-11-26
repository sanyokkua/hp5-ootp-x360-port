# OotP port log

Harry Potter and the Order of the Phoenix (Xbox 360, USA, title 45410819), step by step: the decisions and what went wrong.

**Current state:** 0.0.1, unreleased. The tree builds for `SB_GAME=hp5` with no game hooks; boot work has not started.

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

## 3. Next

1. Build and boot with `NFSMW_GAME_DIR=$PWD/game-hp5/files`; fix boot blockers one log line at a time
   (`NFSMW_STUB_CONTINUE=1` to go past unimplemented imports).
2. Find `GetExitCodeThread` and the D3D hang check by their fingerprints first (section 2): both broke boots in ProStreet
   and Undercover.

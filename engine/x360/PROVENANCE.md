# Where the Xbox 360 runtime comes from

`engine/x360` is the porting kit's own code (MIT). It stands in for the console: memory, CPU helpers, kernel, graphics, sound, and the Mac
window around them.

Other projects have solved the same problems, under licences this code does not take over (GPL-3.0) or for other platforms. Their code was
kept out by a fixed split of roles:

1. **Readers** looked at the other projects and at public descriptions of the console, and wrote fact sheets: formats, addresses, register
   meanings, behaviour, known faults, in their own words. No code, not even rewritten line by line.
2. **Writers** wrote the files here from the fact sheets, the game's own behaviour and public documents. They never opened the other
   projects' sources.

Reading and writing were kept apart: the writing side had only the sheets.

What is not our own here, and keeps its authors' licence:

| What | Where | Licence |
|---|---|---|
| XenonRecomp by hedge-dev and contributors: the recompiler, and the header its output is compiled with | `tools/recomp/xenonrecomp` | MIT; the libraries inside it have their own (`thirdparty/`) |
| Parts of Xenia by Ben Vanik and contributors: the update file reader, the tables of the console's function names | `tools/recomp/xenonrecomp/XenonUtils`: `xex_patcher.*`, `xbox/` | BSD-3-Clause |
| FFmpeg's XMA decoder | `third_party/ffmpeg` | LGPL-2.1-or-later |
| Dear ImGui by Omar Cornut | `overlay/third_party/imgui` | MIT |

When a file is added here whose facts come from another project, name that project in the porting kit's platform notes, not its code here.

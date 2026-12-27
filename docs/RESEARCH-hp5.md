# Harry Potter and the Order of the Phoenix research dossier

What is known of the disc and the program. Facts only, each with its source and a date.
Mark what is unverified. No game data: hashes, names, sizes and addresses, never bytes of the executable.
Status: go. Last updated: 2026-12-27.

## 1. Identity

| Item | Value | How found |
|---|---|---|
| Game, studio, year | Harry Potter and the Order of the Phoenix, EA UK, 2007 | disc, game's own screens |
| Platform | Xbox 360 | |
| Region, title id | USA, `45410819` | XEX header |
| Executable | `default.xex`, basic compression; image 0x82000000, size 0xBA0000, entry 0x8258A060, 312 imports | XEX header |
| Title updates | none known to this project; not searched for | |

## 2. Disc facts

`data.big`, `data2.big`, `data3.big` (BIGF archives with `.rpk` and `.sdt` files, English only), `movies.big` and `movies2.big` (55 VP6 movies), `music.big`, `default.xex`.
SHA-256 of all seven: `games/hp5/files.json`. The game also asks for `data4.big`, `data5.big`, `movies3.big` and a language file that the disc does not have; it goes on without them.

## 3. Engine evidence

Names `eauk_*` and `rw::core` in the program; the path of its symbol file is `z:\phoenix\code\release_x360\game\built\x360\hp_unity_f.pdb`. The engine of EA UK, shared with
Harry Potter and the Half-Blood Prince. The world runs in steps of 50 ms (20 a second); the game draws pictures between two steps itself.

## 4. References

The code of this port is its own and the shared layer's; tools and libraries: `THIRD_PARTY_NOTICES.md`.

No search for other ports, demos or symbol files is on record.

## 5. Symbols found

None used. Function bounds come from the program's `.pdata` table and the shared layer's analysis.

## 6. Risks

| Risk | Evidence | Mitigation |
|---|---|---|
| CPU recompiler | the whole program is translated, no function missing | |
| Runtime and GPU | plays up to the Gryffindor common room (6 %), no missing system function up to there | the rest of the story is not tested |
| Compile time of generated code with Apple clang | the whole installation took 4 to 6 minutes on a busy M1 Pro | |
| Legal: own disc only; symbol facts (names, addresses, types) from public lists, never vendor or commit a prototype, debug build, leaked SDK or anything derived from their bytes; reference licences | own disc only, no such source used | |

## 7. Decision

Go, on the shared Xbox 360 layer: the program translated ahead, the console's graphics commands drawn with Metal, shaders and pipelines prepared before play.
The disc check compares SHA-256 of the seven files.

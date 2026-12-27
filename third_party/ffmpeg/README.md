# FFmpeg's XMA decoder

`libxma.dylib`: the sound decoder of the Xbox 360 runtime. It holds the part of FFmpeg that decodes XMA (`src/`) and a
small interface of our own (`xma_library.h`, `xma_library.c`, MIT).

- **Origin:** FFmpeg 9.0.3, https://ffmpeg.org/releases/ffmpeg-9.0.3.tar.xz, SHA-256
  `ca9648b3add91f598ae8fecdddc18d8e58adc210efff22fd14a3ed39664aa7da`, signature checked with FFmpeg's release key
  (`FCF986EA15E6E293A5644F10B4322F04D67658D8`).
- **Licence:** LGPL 2.1 or later (`src/COPYING.LGPLv2.1`, `src/LICENSE.md`). No GPL or non-free part is in it. It is a
  library of its own so that everybody can put a changed one in its place: change `src/`, run `build.sh <folder>` and
  copy the new `libxma.dylib` over the one in the app (then sign the app again: `codesign -f -s - <app>`).
- **Contents:** the 66 source files that the `xma1` decoder needs, their headers, and the configuration FFmpeg's
  `configure` wrote for arm64 macOS without assembly. `vendor.sh <archive>` makes `src/` again from the official
  archive; `build.sh` needs only clang and downloads nothing.

## Changes (`xma.patch`, all in `libavcodec/wmaprodec.c`)

1. One stream of one or two channels per decoder, and small queues: a console has 320 decoders.
2. No samples are held back. FFmpeg keeps up to 4096 back to put several streams in step; here there is only one.
3. The timing of the console: the first frame is put out too, and all samples come 192 earlier. FFmpeg drops 512 + 64
   samples at the start; games drop 384 of the console's. Checked with the sounds of Need for Speed Most Wanted: every
   stream then has the samples its header names, and loops close without a jump.

The third change relies on the overlap between two frames being 128 samples long. It was in all 17,087 frames looked at.

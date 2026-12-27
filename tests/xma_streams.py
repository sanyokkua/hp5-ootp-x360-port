#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Takes XMA streams out of an EA game's own files, for audio_test.sh. The result is game data: never commit it.

  xma_streams.py <file with sound banks, as NFS/ZZDATA5.BIN> <output folder> [one stream in N, default 40]

Looks for EA's sound header: 03 (codec: XMA), (channels - 1) * 4, sample rate, sample count; then blocks of
{u32 size, u32 samples, u32 stream size * 4 | rate id, packets}. Stereo is rare, so all stereo streams are taken.
"""
import re, sys
from pathlib import Path

data = Path(sys.argv[1]).read_bytes()
out = Path(sys.argv[2])
every = int(sys.argv[3]) if len(sys.argv) > 3 else 40
out.mkdir(parents=True, exist_ok=True)
u32 = lambda at: int.from_bytes(data[at:at + 4], "big")
seen, found, written = set(), 0, 0
for m in re.finditer(rb"\x03([\x00\x04])\xbb\x80([\x00\x20])", data):
    block = m.start() + (12 if m[2][0] else 8)          # a loop start follows the sample count
    size, samples, stream = u32(block), u32(block + 4), u32(block + 8) >> 2
    if stream + 8 != size or stream < 100 or size > 1 << 20 or not 0 < samples < 1 << 24:
        continue
    packets = data[block + 12:block + 8 + stream]
    if packets in seen:
        continue
    seen.add(packets)
    found += 1
    if m[1][0] or found % every == 0:
        (out / f"{m.start():08x}_{samples}_{m[1][0] // 4 + 1}.xma").write_bytes(packets)
        written += 1
print(f"{found} streams, {written} written")

#!/usr/bin/python3 -IB
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""xex_title_image.py <image.bin> <out.png>: the game's title image, for the app's icon. It is a PNG in the title's own data file
(XDBF) inside the program: a table of 18-byte entries (u16 kind, u64 id, u32 offset, u32 size), big-endian; kind 2 is a picture,
id 0x8000 the title's. The picture is the disc's: it is made at install time and never stored in a repository."""
import struct
import sys


def title_image(data):
    at = data.find(b"XDBF")
    while at >= 0:
        _version, entries, used, free, _free_used = struct.unpack_from(">5I", data, at + 4)
        if used <= entries <= 0x10000:
            start = at + 24 + entries * 18 + free * 8
            for i in range(used):
                kind, name, offset, size = struct.unpack_from(">HQII", data, at + 24 + i * 18)
                picture = data[start + offset:start + offset + size]
                if kind == 2 and name == 0x8000 and picture[:8] == b"\x89PNG\r\n\x1a\n":
                    return picture
        at = data.find(b"XDBF", at + 4)
    return None


def main(argv):
    with open(argv[1], "rb") as f:
        picture = title_image(f.read())
    if not picture:
        print("no title image in " + argv[1], file=sys.stderr)
        return 1
    with open(argv[2], "wb") as f:
        f.write(picture)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv) if len(sys.argv) == 3 else "usage: xex_title_image.py <image.bin> <out.png>")

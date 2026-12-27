# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""Unpacks a made-up program with xexdump: every block's data is there, and the image is as long as the header says."""
import glob
import os
import struct
import subprocess
import tempfile
import unittest

RECOMP = os.path.join(os.path.dirname(os.path.realpath(__file__)), "..", "tools", "recomp")
BLOCKS = [(0x9000, 0x7000), (0x4000, 0x4000), (0x8000, 0)]     # data, then zeros
IMAGE = 0x28000                                                # 0x8000 more than the blocks make


def program():
    parts = [bytearray(bytes([i + 1]) * data) for i, (data, _) in enumerate(BLOCKS)]
    head = bytearray(0x200)
    struct.pack_into("<I", head, 0x3C, 0x80)
    head[0:2] = b"MZ"
    struct.pack_into("<4sHH", head, 0x80, b"PE\0\0", 0x1F2, 1)
    struct.pack_into("<H", head, 0x80 + 20, 0xE0)
    struct.pack_into("<8s4I", head, 0x80 + 24 + 0xE0, b".text", 0x1000, 0x1000, 0x1000, 0x1000)
    parts[0][:0x200] = head
    data = bytearray(0x400)
    entries = [(0x3FF, 0x80), (0x10100, 0x82001000), (0x10201, 0x82000000)]
    struct.pack_into(">4s5I", data, 0, b"XEX2", 1, len(data), 0, 0x100, len(entries))
    for i, entry in enumerate(entries):
        struct.pack_into(">II", data, 24 + 8 * i, *entry)
    struct.pack_into(">IHH", data, 0x80, 8 + 8 * len(BLOCKS), 0, 1)          # not encrypted, blocks
    for i, block in enumerate(BLOCKS):
        struct.pack_into(">II", data, 0x88 + 8 * i, *block)
    struct.pack_into(">I", data, 0x104, IMAGE)
    return bytes(data) + b"".join(parts), b"".join(bytes(p) + bytes(z) for p, (_, z) in zip(parts, BLOCKS))


class XexDump(unittest.TestCase):
    def test_every_block(self):
        with tempfile.TemporaryDirectory() as t:
            source = os.path.join(RECOMP, "xenonrecomp")
            other = os.path.join(source, "thirdparty")
            include = ["-I" + os.path.join(source, "XenonUtils")] + ["-I" + os.path.join(other, d) for d in (
                "disasm", "libmspack/libmspack/mspack", "tiny-AES-c", "TinySHA1", "xxHash")]
            flags, objects = ["-O1", "-w", "-fsanitize=address"] + include, []
            for name in ("disasm/disasm.c", "disasm/ppc-dis.c", "libmspack/libmspack/mspack/lzxd.c", "tiny-AES-c/aes.c"):
                objects.append(os.path.join(t, os.path.basename(name) + ".o"))
                subprocess.run(["clang", *flags, "-c", os.path.join(other, name), "-o", objects[-1]], check=True)
            tool = os.path.join(t, "xexdump")
            subprocess.run(["clang++", "-std=c++20", *flags, os.path.join(RECOMP, "xexdump.cpp"), *glob.glob(os.path.join(source, "XenonUtils", "*.cpp")),
                            *objects, "-o", tool], check=True)
            data, want = program()
            with open(os.path.join(t, "default.xex"), "wb") as f:
                f.write(data)
            run = subprocess.run([tool, os.path.join(t, "default.xex"), t], capture_output=True)
            self.assertEqual(run.returncode, 0, run.stderr[-3000:])
            with open(os.path.join(t, "image.bin"), "rb") as f:
                got = f.read()
            self.assertEqual(len(got), IMAGE)
            self.assertTrue(got == want + bytes(IMAGE - len(want)))


if __name__ == "__main__":
    unittest.main()

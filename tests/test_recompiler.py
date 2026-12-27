# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""The recompiler from machine code to an answer: a made-up program of a few instructions is translated, compiled and run.
RECOMPILER_BUILD=<folder>: where the recompiler is built and kept (else a temporary folder)."""
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
RECOMP = os.path.join(ROOT, "tools", "recomp")
BASE = 0x82001000                                       # of the code; the image begins before it
TEXT = 0x1000
CODE = {
    0x00: [0x10A06A8A, 0x4E800020],                                                             # vrfip v5,v13; blr
    0x10: [0x7D8802A6, 0x7C6803A6, 0x4E800021, 0x7D8803A6, 0x38630001, 0x4E800020],              # call r3 through LR, add 1
    0x30: [0x7C8802A6, 0x38600029, 0x4E800020],                                                 # r4 = LR, r3 = 41
    0x40: [0x7CA3204E, 0x4E800020],                                                             # lvehx v5,r3,r4; blr
}
MAIN = """
#include "ppc_recomp_shared.h"
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>
extern "C" uint64_t x360_timebase(void) { return 0; }
void x360_bad_call(PPCContext &, uint8_t *, uint32_t a) { printf("bad call %X\\n", a); exit(1); }
int main()
{
    uint8_t *base = (uint8_t *)mmap(nullptr, 1ull << 32, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
    for (int i = 0; PPCFuncMappings[i].guest; i++) PPC_LOOKUP_FUNC(base, PPCFuncMappings[i].guest) = PPCFuncMappings[i].host;
    PPCContext ctx{};
    const float in[4] = {1.25f, -1.25f, 3.0f, -0.5f};
    for (int i = 0; i < 4; i++) ctx.v13.f32[i] = in[i];
    PPC_CALL_INDIRECT_FUNC(0x82001000);
    printf("%g %g %g %g\\n", ctx.v5.f32[0], ctx.v5.f32[1], ctx.v5.f32[2], ctx.v5.f32[3]);
    ctx.r3.u64 = 0x82001030, ctx.lr = 0x1234;
    PPC_CALL_INDIRECT_FUNC(0x82001010);
    printf("%u %X %X\\n", ctx.r3.u32, ctx.r4.u32, (unsigned)ctx.lr);
    for (int i = 0; i < 16; i++) base[0x10000 + i] = (uint8_t)i;
    ctx.r3.u64 = 0x10000, ctx.r4.u64 = 7;                       // the halfword at 6: element 3, an odd address is rounded down
    PPC_CALL_INDIRECT_FUNC(0x82001040);
    printf("%04X\\n", ctx.v5.u16[7 - 3]);
}
"""


def xex():
    """A made-up default.xex, plain and unpacked: its Windows image has the code in .text and an empty .pdata (no function records)."""
    text = bytearray(0x50)
    for at, words in CODE.items():
        struct.pack_into(">%dI" % len(words), text, at, *words)
    image = bytearray(0x3000)
    struct.pack_into("<2s58xI", image, 0, b"MZ", 0x80)
    struct.pack_into("<4s2H3I2H", image, 0x80, b"PE\0\0", 0x1F2, 2, 0, 0, 0, 224, 0)
    struct.pack_into("<H", image, 0x98, 0x10B)
    for i, (name, at, size, flags) in enumerate(((b".text", TEXT, len(text), 0x60000020), (b".pdata", 0x2000, 0, 0x40000040))):
        struct.pack_into("<8s6I2HI", image, 0x178 + 40 * i, name, size, at, size, at, 0, 0, 0, 0, flags)
    image[TEXT:TEXT + len(text)] = text
    head = bytearray(0x1000)
    entries = [(0x3FF, 0x40), (0x10100, BASE), (0x10201, BASE - TEXT)]                          # format, entry point, image base
    struct.pack_into(">4s5I", head, 0, b"XEX2", 1, len(head), 0, 0x100, len(entries))
    for i, entry in enumerate(entries):
        struct.pack_into(">II", head, 24 + 8 * i, *entry)
    struct.pack_into(">IHH", head, 0x40, 8, 0, 0)                                               # neither encrypted nor packed
    struct.pack_into(">II", head, 0x100, 0x184, len(image))
    struct.pack_into(">I", head, 0x110 + 0x100, BASE - TEXT)
    return bytes(head + image)


class Recompiler(unittest.TestCase):
    def test_instructions(self):
        with tempfile.TemporaryDirectory() as t:
            tools = os.environ.get("RECOMPILER_BUILD") or os.path.join(t, "tools")
            subprocess.run(["bash", os.path.join(RECOMP, "build_recompiler.sh"), tools], check=True)
            os.mkdir(os.path.join(t, "gen"))
            with open(os.path.join(t, "default.xex"), "wb") as f:
                f.write(xex())
            with open(os.path.join(t, "tables.toml"), "w") as f:
                f.write("")
            with open(os.path.join(t, "one.toml"), "w") as f:
                f.write('[main]\nfile_path = "default.xex"\nout_directory_path = "gen"\nswitch_table_file_path = "tables.toml"\n'
                        "functions_are_complete = true\nfunctions = [%s]\n"
                        % ",".join("{address=0x%X,size=%d}" % (BASE + a, 4 * len(w)) for a, w in CODE.items()))
            xr = os.path.join(RECOMP, "xenonrecomp")
            said = subprocess.run([os.path.join(tools, "XenonRecomp"), "one.toml", os.path.join(xr, "XenonUtils", "ppc_context.h")],
                                  cwd=t, check=True, capture_output=True, text=True).stdout
            for word in ("Unrecognized", "Unable", "Unsupported"):
                self.assertNotIn(word, said)
            with open(os.path.join(t, "main.cpp"), "w") as f:
                f.write(MAIN)
            gen = [os.path.join("gen", n) for n in os.listdir(os.path.join(t, "gen")) if n.endswith(".cpp")]
            subprocess.run(["/usr/bin/clang++", "-std=c++20", "-O1", "-w", "-ffp-contract=off", "-Igen", "-I" + os.path.join(ROOT, "engine/x360/cpu"),
                            "-I" + os.path.join(xr, "thirdparty", "simde"), "main.cpp", *gen, "-o", "one"], cwd=t, check=True)
            out = subprocess.run([os.path.join(t, "one")], check=True, capture_output=True, text=True).stdout.splitlines()
        self.assertEqual(out, ["2 -1 3 -0", "42 8200101C 1234", "0607"])


if __name__ == "__main__":
    unittest.main()

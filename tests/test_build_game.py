# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""What the build makes of a program: mac/xex_info.py, mac/make_program.py, the icon's picture, and that the stand-ins for missing kernel
functions compile and give way to real ones."""
import os
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..")
sys.path[:0] = [HERE, os.path.join(ROOT, "mac"), os.path.join(ROOT, "mac", "icon")]
import make_program  # noqa: E402
import xex_build  # noqa: E402
import xex_info  # noqa: E402
import xex_title_image  # noqa: E402

IMPORTS = "82000400 __imp__KeOne\n82000410 variable __imp__KeData\n82000420 __imp__KeTwo\n"


class Program(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.t = tmp.name

    def write(self, name, data):
        path = os.path.join(self.t, name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def test_the_header(self):
        self.assertEqual(xex_info.header(xex_build.xex()), {
            "header_size": 0x200, "image_size": 0x30000, "entry_point": 0x82001000, "image_base": 0x82000000, "stack_size": 0x20000,
            "title_id": xex_build.TITLE, "tls_slots": 64, "tls_data": 0x82002000, "tls_data_size": 16, "tls_raw_size": 32})
        for bad in (b"", b"XEX2", b"XBEH" + bytes(1000), xex_build.xex()[:0x100]):
            with self.assertRaises(xex_info.NotXex):
                xex_info.header(bad)

    def test_a_line_that_is_no_import(self):
        with self.assertRaises(ValueError):
            make_program.imports("something else\n")

    def test_the_program_file(self):
        xex, imports = self.write("default.xex", xex_build.xex()), self.write("imports.txt", IMPORTS.encode())
        self.assertEqual(make_program.main(["", xex, self.t, self.t]), 0)
        with open(os.path.join(self.t, "xex_header.bin"), "rb") as f:
            self.assertEqual(f.read(), xex_build.xex()[:0x200])
        made = os.path.join(self.t, "x360_program.cpp")
        stamp = os.stat(made).st_mtime_ns
        make_program.main(["", xex, self.t, self.t])
        self.assertEqual(os.stat(made).st_mtime_ns, stamp, "written again without a change")
        # linked with a runtime that has KeTwo only
        self.write("ppc_recomp_shared.h", b"""#pragma once
struct Reg { unsigned long long u64; }; struct PPCContext { Reg r3; unsigned long long lr; };
#define PPC_WEAK_FUNC(x) __attribute__((weak)) void x(PPCContext &__restrict ctx, unsigned char *base)
""")
        main = self.write("main.cpp", b"""#include "ppc_recomp_shared.h"
#include "x360.h"
#include "host/host.h"
#include <cstdarg>
#include <cstdio>
void __imp__KeTwo(PPCContext &__restrict ctx, unsigned char *) { ctx.r3.u64 = 2; }
void x360_log(const char *part, const char *format, ...)
{
    va_list a;
    va_start(a, format);
    printf("%s: ", part), vprintf(format, a), printf("\\n");
}
int main()
{
    printf("%X %X\\n", x360_program.title_id, x360_program.tls_slots);
    for (int again = 0; again < 2; again++)
        for (size_t i = 0; i < x360_import_count; i++)
        {
            PPCContext c = {{7}, 0x82001234};
            if (auto f = (void (*)(PPCContext &, unsigned char *))x360_imports[i].function) f(c, nullptr);
            printf("%X %s %llu\\n", x360_imports[i].address, x360_imports[i].name, c.r3.u64);
        }
}
""")
        out = os.path.join(self.t, "program")
        subprocess.run(["/usr/bin/clang++", "-std=c++20", "-w", "-I" + self.t, "-I" + os.path.join(ROOT, "engine/x360"),
                        "-I" + os.path.join(ROOT, "overlay"), made, main, "-o", out], check=True)
        lines = subprocess.run([out], check=True, capture_output=True, text=True).stdout.splitlines()
        self.assertEqual(lines, ["12340001 40", "kernel: KeOne is not there yet: answers 0 (first called from 82001234)", "82000400 KeOne 0", "82000410 KeData 7",
                                 "82000420 KeTwo 2", "82000400 KeOne 0", "82000410 KeData 7", "82000420 KeTwo 2"])

    def test_the_title_image(self):
        picture = b"\x89PNG\r\n\x1a\n" + b"p" * 20
        entries = struct.pack(">HQII", 1, 0x8000, 0, 4) + struct.pack(">HQII", 2, 0x8000, 4, len(picture))
        data = b"code" * 9 + struct.pack(">4s5I", b"XDBF", 0x10000, 2, 2, 1, 1) + entries + bytes(8) + b"abcd" + picture + b"end"
        self.assertEqual(xex_title_image.title_image(data), picture)
        self.assertIsNone(xex_title_image.title_image(b"XDBF nothing here, but long enough to look"))


if __name__ == "__main__":
    unittest.main()

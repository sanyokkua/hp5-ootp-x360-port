# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""tools/motion_report.py on the lines engine/x360/host/motion_log.h writes: world steps in each picture."""
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import motion_report as M  # noqa: E402

PROGRAM = r"""
#include "motion_log.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
bool x360_env(const char *) { return true; }
void x360_log(const char *part, const char *format, ...)
{
    va_list a;
    va_start(a, format);
    printf("[    1.000] %-6s ", part), vprintf(format, a), puts("");
    va_end(a);
}
int main(int count, char **steps)
{
    if (count > 1 && steps[1][0] == 'f')            // a game that draws on its own thread: "s" a step, "f" the frame ends, "p" its picture is handed over
    {
        for (const char *c = steps[1]; *c; c++) *c == 's' ? motion_log.step(.5f) : *c == 'f' ? motion_log.frame() : motion_log.picture();
        return 0;
    }
    for (int i = 1; i < count; i++)
    {
        for (int k = 0; k < atoi(steps[i]); k++) motion_log.step(.5f);
        motion_log.picture();
    }
}
"""


class Motion(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.TemporaryDirectory()
        cls.program = os.path.join(cls.folder.name, "m")
        with open(cls.program + ".cpp", "w") as f:
            f.write(PROGRAM)
        subprocess.run(["/usr/bin/clang++", "-std=c++20", "-I" + os.path.join(ROOT, "engine/x360/host"), cls.program + ".cpp", "-o", cls.program], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.folder.cleanup()

    def rows(self, steps, shown=()):
        out = subprocess.run([self.program, *map(str, steps)], check=True, capture_output=True, text=True).stdout.splitlines()
        return M.parse(out + ["[    1.000] motion shown %d after %.2f ms" % s for s in shown])

    def test_even(self):
        s = M.summary(self.rows([1] * 60), 1)
        self.assertEqual((s["pictures"], s["fewer"], s["more"], s["shown"]), (60, 0, 0, 0))

    def test_pictures_of_another_thread(self):
        # one step in every frame, but the pictures come early or late: each still shows its own frame
        self.assertEqual([r[2] for r in self.rows(["f" + "sf" * 2 + "p" + "sfsfp" + "p" + "psfsfpp"])], [0, 1, 1, 1, 1, 1])
        # a frame that was never drawn is not lost: the next picture moves by both
        self.assertEqual(sum(r[2] for r in self.rows(["f" + "sf" * 9 + "ppppp"])), 9)

    def test_in_threes(self):
        s = M.summary(self.rows([1] * 3 + [0, 2, 1] * 20), 1)
        self.assertEqual((s["fewer"], s["more"]), (20, 20))

    def test_standing(self):
        self.assertIsNone(M.summary(self.rows([0] * 60), 1))

    def test_shown(self):
        s = M.summary(self.rows([1] * 60, [(n, 25 if n == 9 else 16.67) for n in range(1, 61) if n not in (30, 31)]), 1)
        self.assertEqual((s["shown"], s["uneven"]), (58, 1))


if __name__ == "__main__":
    unittest.main()

# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""The times of the pictures on the screen (engine/x360/host/picture_pace.h): even although pictures are ready early or late."""
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
# The screen shows a picture at its first possible time after the planned one, give or take `latch`: measured on a 120 Hz screen, which takes one
# every 1/120 s (slots 1) or, with a free rate, every 1/240 s (slots 2). These times are not exactly even by the game's clock.
PROGRAM = r"""
#include "picture_pace.h"
#include <cstdio>
#include <random>
int main()
{
    for (int slots : {1, 2})
        for (double hz : {60., 120., 75.})
            for (double stay : {1 / 60., 1 / 30.})
                for (double late : {0., .02, .1})
                {
                    std::mt19937 random(1);
                    std::normal_distribution<> wobble(0, .0015), latch(0, .00025);
                    PicturePace pace;
                    const double refresh = 1 / hz / slots * 1.00005;
                    double plan = 0, shown = 0, wait = 0, now = 0;
                    int uneven = 0, before = 0, jumps = 0;
                    for (int k = 1; k < 3600; k++)
                    {
                        now = std::max(now, 10 + k * stay + wobble(random) + (k == 1800 ? late : 0));     // those behind a late one come with it
                        const double at = pace.next(now, stay, 1 / hz);
                        const double glass = std::ceil((at + latch(random)) / refresh) * refresh;
                        pace.seen(at, glass);
                        if (k > 200) uneven += std::abs(at - plan - stay) > .0025, jumps += std::abs(glass - shown - stay) > .003, wait = std::max(wait, at - now);
                        before += at < now, plan = at, shown = glass;
                    }
                    printf("%d %g %g %g %d %d %d %d\n", slots, hz, stay, late, uneven, before, wait < stay + .009, jumps);
                }
}
"""

# One picture 18 ms late at 30 a second, on 120 Hz; then a few that come every 26 ms. Prints the largest and the smallest step of the plan.
LATE = r"""
#include "picture_pace.h"
#include <cstdio>
int main()
{
    for (bool quick : {false, true})
    {
        PicturePace pace;
        const double stay = 1 / 30.;
        double now = 10, plan = 0, most = 0, least = 1;
        for (int k = 0; k < 400; k++)
        {
            now += quick && k > 200 && k < 210 ? .026 : stay;
            const double at = pace.next(now + (!quick && k == 200 ? .018 : 0), stay, 1 / 120.);
            if (k > 100) most = std::fmax(most, at - plan), least = std::fmin(least, at - plan);
            plan = at;
        }
        printf("%g %g\n", most * 1000, least * 1000);
    }
}
"""


def run(program):
    with tempfile.TemporaryDirectory() as t:
        source = os.path.join(t, "pace.cpp")
        with open(source, "w") as f:
            f.write(program)
        subprocess.run(["/usr/bin/clang++", "-std=c++20", "-I" + os.path.join(ROOT, "engine/x360/host"), source, "-o", source[:-4]], check=True)
        return subprocess.run([source[:-4]], check=True, capture_output=True, text=True).stdout.split("\n")[:-1]


class Pace(unittest.TestCase):
    def test_late_and_quick(self):
        for line in run(LATE):
            most, least = map(float, line.split())
            self.assertLess(most, 59, line)                 # late: up to three refreshes more, not a whole picture of 33 ms
            self.assertGreaterEqual(least, 0, line)         # never ahead of the picture that still waits

    def test_even(self):
        lines = run(PROGRAM)
        self.assertEqual(len(lines), 36)
        for line in lines:
            slots, hz, stay, late, uneven, before, short_wait, jumps = map(float, line.split())
            self.assertLess(uneven, 40, line)               # of 3399
            self.assertEqual((before, short_wait), (0, 1), line)
            if hz != 75:                          # on the glass, not only in the plan
                self.assertLess(jumps, 60, line)      # without a move away from the edge: 165 to 320 on 120 Hz


if __name__ == "__main__":
    unittest.main()

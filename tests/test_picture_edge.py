# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""Parts of menus and gauges outside the game's own picture (engine/x360/host/picture_edge.h): left out, cut, kept or drawn out."""
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
PROGRAM = r"""
#include "picture_edge.h"
#include <cstdio>
// a box with u, v running 0..1 over it; `order`: how the corners follow each other
static void box(float l, float t, float r, float b, float ex, float ey, bool strip = false)
{
    EdgeCorner<2> c[4] = {{l, t, {0, 0}}, {r, t, {1, 0}}, {r, b, {1, 1}}, {l, b, {0, 1}}};
    if (strip) std::swap(c[2], c[3]);
    const int what = (int)cut_at_edge(c, ex, ey, 1, 1);
    const auto &d = c[strip ? 3 : 2];
    printf("%d  %g %g %g %g  %g %g %g %g\n", what, c[0].x, c[0].y, d.x, d.y, c[0].value[0], c[0].value[1], d.value[0], d.value[1]);
}
static void turned(float x, float y, float r)
{
    EdgeCorner<2> c[4] = {{x, y - r}, {x + r, y}, {x, y + r}, {x - r, y}};
    printf("%d\n", (int)cut_at_edge(c, 0, 1, 1, 1));
}
static void cover(float l, float t, float r, float b, float x, float y, bool turn = false)
{
    EdgeCorner<2> c[4] = {{l, t}, {r, t}, {r, b}, {l, b}};
    if (turn) c[0].x += .3f, c[2].x -= .3f;
    const bool changed = cover_to_edge(c, 1, 1, x, y);
    printf("%d  %g %g %g %g\n", changed, c[0].x, c[0].y, c[2].x, c[2].y);
}
static void ground(float l, float t, float r, float b, float x, float y)
{
    EdgeCorner<2> c[4] = {{l, t, {0, 0}}, {r, t, {1, 0}}, {r, b, {1, 1}}, {l, b, {0, 1}}};
    const bool changed = cover_to_edge(c, 1, 1, x, y, 0);
    printf("%d  %g %g %g %g  %g %g %g %g\n", changed, c[0].x, c[0].y, c[2].x, c[2].y, c[0].value[0], c[0].value[1], c[2].value[0], c[2].value[1]);
}
int main()
{
    box(-.5, -.5, .5, .5, 1, 1);            // inside
    box(-.5, 1.1, .5, 1.4, 1, 1);           // parked below
    box(-1.5, 0, -1, .5, 1, 1);             // parked on the left, touching the edge
    box(0, .5, .5, 1.5, 1, 1);              // half over the lower edge
    box(0, .5, .5, 1.5, 1, 1, true);
    box(-2, -.5, 0, .5, 1, 1);              // half over the left edge
    box(-1, -1, 1, 1, 1, 1);                // a fade
    box(-1.2, -1.2, 1.2, 1.2, 1, 1);        // a larger one
    box(-1.2, .5, 1.2, 1.5, 1, 1);          // a bar from side to side, half over the lower edge: a cover
    box(1.5, .5, 2.5, 1.5, 0, 1);           // no edge at the sides
    turned(0, 0, .5), turned(0, 1.1, .5), turned(0, .9, .5), turned(0, 2, .5);
    cover(-1.2, -1.1, 1.2, 1.1, 2, 0);      // a fade in a wide picture
    cover(-1.2, -1.1, 1.2, 1.1, 0, 1.25);   // in a tall one
    cover(-.6, -1.1, 1.2, 1.1, 2, 0);       // a run of colours at the right side
    cover(-.6, -1.1, .6, 1.1, 2, 0);        // stands free of both sides
    cover(-1.2, -.5, 1.2, .5, 2, 0);        // a bar from side to side
    cover(-.8, -1.1, 1.1, 1.1, 0, 1.25);    // a layer over a part, from top to bottom
    cover(-.8, -.5, 1.1, .5, 2, 0);         // a plate at the right edge
    cover(-1.2, -.5, 1.2, 1, 0, 1.25);      // a bar at the lower edge of a tall picture
    cover(-3, -3, 3, 3, 2, 0);              // reaches farther already
    cover(1.2, -1.1, 1.5, 1.1, 2, 0);       // parked outside
    cover(-1.2, -1.1, 1.2, 1.1, 2, 0, true);
    ground(-1.2, -1, 2.8, 1, 0, 1.25);      // a map that moves under a tall picture: its picture goes on
    ground(-1, -1, 3, 1, 1.5, 0);           // under a wide one, at its left end
}
"""


class Edge(unittest.TestCase):
    def test_cut(self):
        with tempfile.TemporaryDirectory() as t:
            source = os.path.join(t, "edge.cpp")
            with open(source, "w") as f:
                f.write(PROGRAM)
            subprocess.run(["/usr/bin/clang++", "-std=c++20", "-Wall", "-Werror", "-I" + os.path.join(ROOT, "engine/x360/host"), source, "-o", source[:-4]], check=True)
            lines = subprocess.run([source[:-4]], check=True, capture_output=True, text=True).stdout.split("\n")[:-1]
        self.assertEqual(lines, [
            "0  -0.5 -0.5 0.5 0.5  0 0 1 1",
            "2  -0.5 1.1 0.5 1.4  0 0 1 1",
            "2  -1.5 0 -1 0.5  0 0 1 1",
            "1  0 0.5 0.5 1  0 0 1 0.5",
            "1  0 0.5 0.5 1  0 0 1 0.5",
            "1  -1 -0.5 0 0.5  0.5 0 1 1",
            "0  -1 -1 1 1  0 0 1 1",
            "0  -1.2 -1.2 1.2 1.2  0 0 1 1",
            "0  -1.2 0.5 1.2 1.5  0 0 1 1",
            "1  1.5 0.5 2.5 1  0 0 1 0.5",
            "0", "2", "0", "2",
            "1  -2 -1.1 2 1.1",
            "1  -1.2 -1.25 1.2 1.25",
            "1  -0.6 -1.1 2 1.1",
            "0  -0.6 -1.1 0.6 1.1",
            "1  -2 -0.5 2 0.5",
            "1  -0.8 -1.25 1.1 1.25",
            "0  -0.8 -0.5 1.1 0.5",
            "1  -1.2 -0.5 1.2 1.25",
            "0  -3 -3 3 3",
            "0  1.2 -1.1 1.5 1.1",
            "0  -0.9 -1.1 0.9 1.1",
            "1  -1.2 -1.25 2.8 1.25  0 -0.125 1 1.125",
            "1  -1.5 -1 3 1  -0.125 0 1 1"])


if __name__ == "__main__":
    unittest.main()

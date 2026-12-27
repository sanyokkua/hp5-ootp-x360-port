# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""The picture's shape and look (engine/x360/host/picture_look.h)."""
import os
import subprocess
import tempfile
import unittest

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
PROGRAM = r"""
#include "picture_look.h"
#include <cstdio>
int failed = 0;
#define CHECK(a) do { if (!(a)) printf("line %d: %s\n", __LINE__, #a), failed = 1; } while (0)
static bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }
int main()
{
    const float own = 16.0f / 9;
    CHECK(picture_shape(own, 0).original() && picture_shape(own, 1280 / 720.0f).original() && picture_shape(own, 1366 / 768.0f).original());
    for (float wanted : {1.0f, 4 / 3.0f, 1.547f, 1.6f, 21 / 9.0f, 32 / 9.0f, 4.0f})
    {
        const PictureShape s = picture_shape(own, wanted);
        CHECK(near(s.aspect, wanted) && !s.original());
        CHECK(near(std::max(s.x, s.y), 1));                          // one direction as it was, the other sees more
        CHECK(near(s.x * s.aspect / s.y, own));                      // a circle stays a circle
        CHECK((wanted > own) == (s.x < 1));
    }
    CHECK(near(picture_shape(own, 50).aspect, 4) && near(picture_shape(own, 0.1f).aspect, 1));
    auto box = [](int w, int h, float a, int x, int y, int bw, int bh) {
        const PictureBox b = picture_box(w, h, a);
        return b.x == x && b.y == y && b.w == bw && b.h == bh;
    };
    CHECK(box(1280, 720, own, 0, 0, 1280, 720) && box(3456, 2168, own, 0, 112, 3456, 1944) && box(3440, 1440, own, 440, 0, 2560, 1440));
    CHECK(box(3456, 2168, 3456 / 2168.0f, 0, 0, 3456, 2168) && box(1001, 777, 1001 / 777.0f, 0, 0, 1001, 777));
    CHECK(PICTURE_LOOKS[0].look == PictureLook{} && PictureLook{} + PictureLook{} == PictureLook{});
    for (const NamedLook &n : PICTURE_LOOKS) CHECK(n.look + PictureLook{} == n.look);
    return failed;
}
"""


class Look(unittest.TestCase):
    def test_shape_and_look(self):
        with tempfile.TemporaryDirectory() as t:
            source = os.path.join(t, "look.cpp")
            with open(source, "w") as f:
                f.write(PROGRAM)
            subprocess.run(["/usr/bin/clang++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I" + os.path.join(ROOT, "engine/x360/host"), source, "-o",
                            source[:-4]], check=True)
            r = subprocess.run([source[:-4]], capture_output=True, text=True)
        self.assertEqual((r.stdout, r.returncode), ("", 0))


if __name__ == "__main__":
    unittest.main()

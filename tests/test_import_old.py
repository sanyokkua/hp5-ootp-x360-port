# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""Saves, profile and settings of a port's version on the earlier runtime come over once (engine/x360/host/import_old.cpp)."""
import os
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.realpath(__file__))
ENGINE = os.path.join(HERE, "..", "engine", "x360")


class ImportOld(unittest.TestCase):
    def test_made_up_player(self):
        with tempfile.TemporaryDirectory() as d:
            program = os.path.join(d, "t")
            subprocess.run(["xcrun", "clang++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-mmacosx-version-min=15.0", "-I" + ENGINE,
                            os.path.join(HERE, "import_old_test.cpp"), os.path.join(ENGINE, "host", "import_old.cpp"), "-o", program], check=True)
            run = subprocess.run([program, os.path.join(d, "data")], stdout=subprocess.PIPE, text=True, timeout=60)
            self.assertEqual(run.returncode, 0, run.stdout)


if __name__ == "__main__":
    unittest.main()

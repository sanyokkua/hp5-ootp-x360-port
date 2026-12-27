# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""tests/no_game_code.py finds what must not be in a DMG."""
import hashlib
import json
import os
import random
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import no_game_code  # noqa: E402

IMAGE = random.Random(1).randbytes(100000) if hasattr(random.Random, "randbytes") else os.urandom(100000)


def blob(data):
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


class NoGameCode(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.t = tmp.name
        self.write("disc/default.xex", b"X" * 500)
        self.write("disc/Data/Track.big", b"t" * 700)
        self.write("build/gen/ppc_recomp.0.cpp", b"void f() {}" * 20)
        self.write("build/dump/image.bin", IMAGE)           # code, then data
        self.write("build/dump/sections.txt", b"base 82000000 size 186A0 entry 82000000\n.text 82000000 8200F000 flags 2\n.data 8200F000 820186A0 flags 1\n")
        self.write("dmg/kit/mac/tool.sh", b"echo hello" * 50)
        self.write("root/games/one/game.json", json.dumps({"copy": ["default.xex", "Data"], "data_files": ["*.big"]}).encode())
        self.addCleanup(setattr, no_game_code, "ROOT", no_game_code.ROOT)
        no_game_code.ROOT = os.path.join(self.t, "root")

    def write(self, name, data):
        path = os.path.join(self.t, name)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    def problems(self):
        return no_game_code.check(os.path.join(self.t, "dmg"), [(os.path.join(self.t, "disc"), os.path.join(self.t, "build"))])

    def test_data_may_be_like_the_programs(self):
        self.write("dmg/kit/libs/tables.dylib", IMAGE[0xF000:])
        self.assertEqual(self.problems(), [])

    def test_only_the_installers_own_icon(self):
        icon = "dmg/One - Installer 1.0.app/Contents/Resources/icon.icns"
        svg = '<svg xmlns="http://www.w3.org/2000/svg" width="1024" height="1024"><rect width="1024" height="1024" fill="%s"/></svg>'
        self.write("root/installer/icon.svg", (svg % "blue").encode())
        self.write(icon, b"")
        subprocess.run(["/bin/bash", os.path.join(HERE, "..", "installer", "dmg", "make_icon.sh"),
                        os.path.join(self.t, "root/installer/icon.svg"), os.path.join(self.t, icon)], check=True)
        self.assertEqual(self.problems(), [])
        self.write("dmg/kit/game.icns", b"another")
        self.assertEqual(self.problems(), ["a game or generated file by name: kit/game.icns"])
        os.remove(os.path.join(self.t, "dmg/kit/game.icns"))
        self.write("root/installer/icon.svg", (svg % "red").encode())       # the icon is not made from this drawing
        self.assertEqual(self.problems(), ["a game or generated file by name: " + icon[4:]])

    def test_clean(self):
        self.assertEqual(self.problems(), [])

    def test_the_kits_own_folder_may_be_named_like_the_discs(self):
        own = b"int own;" * 20
        self.write("root/kit.lock", json.dumps({"files": {"engine/data/own.cpp": ["100644", blob(own)]}}).encode())
        self.write("dmg/kit/engine/data/own.cpp", own)
        self.assertEqual(self.problems(), [])
        self.write("dmg/kit/engine/data/other.cpp", own)            # the kit's text, but not its file
        self.write("dmg/kit/engine/data/own.cpp", own + b"changed")
        self.assertEqual(len([p for p in self.problems() if "named like a file of the disc" in p]), 2)
        os.remove(os.path.join(self.t, "root/kit.lock"))
        self.write("dmg/kit/engine/data/own.cpp", own)
        self.assertEqual(len(self.problems()), 2)

    def test_the_kits_own_file_is_checked_all_the_same(self):
        data = b"t" * 700                                           # the disc's Track.big
        self.write("root/kit.lock", json.dumps({"files": {"data/x.h": ["100644", blob(data)]}}).encode())
        self.write("dmg/kit/data/x.h", data)
        self.assertTrue([p for p in self.problems() if "equal to the disc's" in p])

    def test_each_kind(self):
        cases = {"by name": ("a/new.wmv", b""), "named like a file of the disc": ("TRACK.BIG", b"other"),
                 "equal to the disc's": ("readme", b"t" * 700), "equal to generated": ("notes", b"void f() {}" * 20),
                 "a piece of the game's program": ("table", b"." + IMAGE[20000:36000]),
                 "translated functions": ("list", b" ".join(b"sub_%08X" % i for i in range(200))),
                 "home folder": ("path", os.path.expanduser("~/x").encode())}
        for want, (name, data) in cases.items():
            with self.subTest(want):
                self.write("dmg/kit/bad/" + name, data)
                self.assertTrue([p for p in self.problems() if want in p])
                shutil.rmtree(os.path.join(self.t, "dmg/kit/bad"))


if __name__ == "__main__":
    unittest.main()

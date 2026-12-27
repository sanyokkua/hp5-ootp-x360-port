# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""installer/probe.py: what it says of a disc image or a folder.   /usr/bin/python3 -IB -m unittest discover -s tests -p 'test_*.py'"""
import glob
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xdvdfs_build  # noqa: E402
import xex_build  # noqa: E402

PROGRAM = xex_build.xex()
PAL = xex_build.xex(body=b"other")


class Probe(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="a port ")
        self.addCleanup(tmp.cleanup)
        self.t = tmp.name

    def ask(self, target, **kit):
        folder = os.path.join(self.t, "kit%d" % len(os.listdir(self.t)))
        xex_build.kit(folder, PROGRAM, other_editions={hashlib.sha256(PAL).hexdigest(): "PAL"}, **kit)
        r = subprocess.run(["/usr/bin/python3", "-IB", os.path.join(folder, "bin", "probe"), target], capture_output=True, text=True, timeout=60)
        self.assertEqual((r.returncode, len(r.stdout.splitlines())), (0, 1), r.stderr)
        answer = json.loads(r.stdout)
        self.assertEqual(set(answer), {"verdict", "game_id", "game", "platform", "region", "edition", "kind", "size_bytes", "hash",
                                       "message", "expected", "missing"})
        self.assertEqual(answer["message"] == "", answer["verdict"] == "ok")
        return answer

    def image(self, tree):
        path = os.path.join(self.t, "disc.iso")
        xdvdfs_build.write_image(path, xdvdfs_build.build(tree)[0])
        return path

    def folder(self, tree):
        top = os.path.join(self.t, "disc")
        for name, data in tree.items():
            path = os.path.join(top, name, "x") if isinstance(data, dict) else os.path.join(top, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(b"x" if isinstance(data, dict) else data)
        return top

    def both(self, tree, verdict, words="", **kit):
        for make in (self.image, self.folder):
            with self.subTest(make.__name__):
                answer = self.ask(make(tree), **kit)
                self.assertEqual(answer["verdict"], verdict, answer)
                self.assertIn(words, answer["message"])
        return answer

    def test_the_game(self):
        answer = self.both({"default.xex": PROGRAM, "Data": {"x": b"x"}}, "ok")
        self.assertEqual((answer["game_id"], answer["region"], answer["edition"]), ("one", "USA", "title 12340001"))

    def test_another_edition_is_named(self):
        self.both({"default.xex": PAL, "Data": {"x": b"x"}}, "wrong_edition", "the PAL edition. This installer needs the USA disc")

    def test_an_unknown_program_of_the_game(self):
        self.both({"default.xex": xex_build.xex(body=b"changed"), "Data": {"x": b"x"}}, "wrong_edition", "a changed copy")

    def test_another_game(self):
        self.both({"default.xex": xex_build.xex(title=5)}, "wrong_game", "Game One")

    def test_no_program(self):
        self.both({"default.xex": b"XBEH"}, "not_platform", "not an Xbox 360 program")

    def test_a_missing_folder(self):
        self.both({"default.xex": PROGRAM}, "incomplete", "Data is missing")

    def test_a_game_that_is_not_ready(self):
        self.both({"default.xex": PROGRAM, "Data": {"x": b"x"}}, "not_ready", "Not yet.", ready=False)

    def test_what_is_no_disc(self):
        path = os.path.join(self.t, "text.iso")
        with open(path, "w") as f:
            f.write("no disc" * 100000)
        self.assertEqual(self.ask(path)["verdict"], "not_platform")
        self.assertEqual(self.ask(self.t)["verdict"], "not_platform")
        self.assertEqual(self.ask(path + ".gone")["verdict"], "unreadable")

    def test_a_link_in_a_folder(self):
        top = self.folder({"default.xex": PROGRAM, "Data": {"x": b"x"}})
        os.symlink("/etc/hosts", os.path.join(top, "Data", "link"))
        self.assertEqual(self.ask(top)["verdict"], "unreadable")

    def test_the_ports_own_games(self):
        """Every ready game of this port has what the probe needs."""
        for path in glob.glob(os.path.join(xex_build.ROOT, "games", "*", "game.json")):
            with open(path) as f:
                game = json.load(f)
            if game["ready"]:
                self.assertRegex(game["xex"]["title_id"], "^0x[0-9A-F]{8}$")
                for digest in [game["xex"]["sha256"], *game["xex"].get("other_editions", {})]:
                    self.assertIsNotNone(re.fullmatch("[0-9a-f]{64}", digest), digest)


if __name__ == "__main__":
    unittest.main()

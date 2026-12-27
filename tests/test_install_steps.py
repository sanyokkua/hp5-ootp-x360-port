# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""installer/install_steps.sh: a whole install, a rebuild and a reinstall from a made-up disc with the build itself replaced, what is
announced, and the swap of the app."""
import hashlib
import json
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xdvdfs_build  # noqa: E402
import xex_build  # noqa: E402

PROGRAM = xex_build.xex()
BUILD = """#!/bin/bash
[ "$1" = "$FAIL_AT" ] && { echo "ERROR no luck"; exit 1; }
if [ "$1" = translate ]; then mkdir -p "$4/dump"; echo image > "$4/dump/image.bin"; echo header > "$4/dump/xex_header.bin"
else echo program > "$6"; fi
echo "PROGRESS 100 Built"
"""
ASSEMBLE = """#!/bin/bash
mkdir -p "$5/Contents/MacOS"; cat "$2" > "$5/Contents/program"
cat > "$5/Contents/MacOS/one" <<'END'
#!/bin/bash
[ "$1" = --prepare ] || exit 9
[ -z "$PREPARE_FAILS" ] || exit 1
echo "PROGRESS 50 Preparing the graphics"; echo "$2" > "$(dirname "$HOME")/prepared"; mkdir -p "$3/prepared"; echo "$2" > "$3/prepared/index.bin"
END
chmod +x "$5/Contents/MacOS/one"
"""


def read(path):
    with open(path) as f:
        return f.read()


class Install(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="an install ")
        self.addCleanup(tmp.cleanup)
        self.t = os.path.realpath(tmp.name)
        self.kit = xex_build.kit(os.path.join(self.t, "kit"), PROGRAM)
        for name, text in (("mac/build_game.sh", BUILD), ("mac/assemble_app.sh", ASSEMBLE), ("VERSION", "1.0\n")):
            with open(os.path.join(self.kit, name), "w") as f:
                f.write(text)
        self.disc = os.path.join(self.t, "disc.iso")
        xdvdfs_build.write_image(self.disc, xdvdfs_build.build({"default.xex": PROGRAM, "Data": {"a.big": b"a" * 5000}, "other": b"o"})[0])
        self.data, self.app = os.path.join(self.t, "player/game"), os.path.join(self.t, "apps/Game One.app")
        os.makedirs(os.path.dirname(self.app))
        self.work = os.path.join(self.t, "player/build")

    def steps(self, mode="install", code="", **env):
        full = dict(os.environ, HOME=os.path.join(self.t, "home"), PORT_SOURCE=self.disc, PORT_APP=self.app, PORT_DATA=self.data,
                    PORT_SAVES=os.path.join(self.t, "player/saves"), PORT_LOGS=os.path.join(self.t, "player/logs"), PORT_KIT=self.kit,
                    PORT_WORK=self.work, PORT_MODE=mode, PORT_GAME="one", PORT_JOBS="2", **env)
        script = os.path.join(self.kit, "bin/install_steps.sh")
        command = ["/bin/bash", "-c", 'source "$1"; ' + code, "_", script] if code else ["/bin/bash", script]
        r = subprocess.run(command, env=full, capture_output=True, text=True, timeout=60)
        return r.returncode, r.stdout.splitlines()

    def test_an_install(self):
        code, out = self.steps()
        self.assertEqual(code, 0, out)
        self.assertEqual([l for l in out if l.startswith("DONE")], ["DONE " + s for s in "clt disc copy translate compile app finish".split()])
        self.assertEqual(sorted(os.listdir(self.data)), ["Data", "default.xex", "image.bin", "xex_header.bin"])
        self.assertEqual(read(os.path.join(self.app, "Contents/program")), "program\n")
        self.assertFalse(os.path.exists(self.work))
        created = [l[8:] for l in out if l.startswith("CREATED")]
        for path in (self.data, self.work, self.app, os.path.join(self.data, "image.bin")):
            self.assertIn(path, created)

    def test_the_new_app_prepares_the_graphics(self):
        code, out = self.steps()
        self.assertEqual(code, 0, out)
        self.assertIn("PROGRESS 77 Preparing the graphics (50%)", out)
        self.assertEqual(read(os.path.join(self.t, "prepared")), self.data + "\n")
        title = subprocess.run(["/bin/bash", "-c", 'source "$1"; game_title', "_", os.path.join(self.kit, "bin/install_steps.sh")],
                               env=dict(os.environ, PORT_KIT=self.kit, PORT_GAME="one"), capture_output=True, text=True).stdout.strip()
        cache = os.path.join(self.t, "home/Library/Application Support", title, "cache/gpu")
        self.assertEqual(os.listdir(os.path.join(cache, "prepared")), ["index.bin"])
        self.assertFalse(os.path.exists(self.work))
        self.data, kept = os.path.join(cache.replace("cache/gpu", "Cache/GPU"), "prepared/game"), self.data
        code, out = self.steps()
        self.assertEqual((code, out[-1][:38]), (1, "ERROR The game keeps its own work file"))
        self.data = kept
        code, out = self.steps("rebuild", PREPARE_FAILS="1")         # the game does it at its start then
        self.assertEqual(code, 0, out)
        self.assertIn("LOG The graphics could not be prepared; the game does it at its first start.", out)

    def test_a_rebuild_needs_no_disc(self):
        self.steps()
        os.remove(self.disc)
        self.assertEqual(self.steps("rebuild")[0], 0)
        code, out = self.steps("reinstall")
        self.assertEqual(code, 0)
        self.assertTrue([l for l in out if l.startswith("LOG The disc image of the first install cannot be used")])
        with open(os.path.join(self.data, "default.xex"), "ab") as f:
            f.write(b"!")
        code, out = self.steps("rebuild")
        self.assertEqual((code, out[-1][:5]), (1, "ERROR"))
        self.assertIn("a changed copy", out[-1])

    def test_every_file_is_checked_when_the_list_is_known(self):
        path = os.path.join(self.kit, "games/one/files.json")
        with open(path, "w") as f:
            json.dump({"default.xex": hashlib.sha256(PROGRAM).hexdigest(), "Data/a.big": hashlib.sha256(b"a" * 5000).hexdigest()}, f)
        self.assertEqual(self.steps()[0], 0)
        self.assertEqual(self.steps("rebuild")[0], 0)
        with open(os.path.join(self.data, "Data/a.big"), "r+b") as f:
            f.write(b"b")
        code, out = self.steps("rebuild")
        self.assertEqual(code, 1)
        self.assertRegex(out[-1], "^ERROR Data/a.big in the game folder is damaged")
        self.assertEqual(self.steps()[0], 0)                # an install from the disc puts it right
        self.assertEqual(self.steps("rebuild")[0], 0)

    def test_another_disc_is_refused(self):
        xdvdfs_build.write_image(self.disc, xdvdfs_build.build({"default.xex": xex_build.xex(title=9)})[0])
        code, out = self.steps()
        self.assertEqual(code, 1)
        self.assertIn("not one this installer supports", out[-1])
        self.assertFalse(os.path.exists(self.data))

    def test_a_failed_build_keeps_the_old_app(self):
        self.steps()
        with open(os.path.join(self.app, "Contents/program"), "w") as f:
            f.write("old")
        for step in ("translate", "compile"):
            code, out = self.steps("rebuild", FAIL_AT=step)
            self.assertEqual((code, [l for l in out if l.startswith("ERROR")]), (1, ["ERROR no luck"]))
        self.assertEqual(read(os.path.join(self.app, "Contents/program")), "old")

    def test_a_swap_that_fails_puts_the_old_app_back(self):
        os.makedirs(self.app)
        os.makedirs(self.work)                      # there is no app.new
        code, _ = self.steps(code="swap_app")
        self.assertEqual((code, os.path.isdir(self.app)), (1, True))

    def test_a_half_copied_new_app_goes_and_the_old_one_comes_back(self):
        os.makedirs(os.path.join(self.app, "old"))
        os.makedirs(os.path.join(self.work, "app.new"))          # a full disk on another volume: mv copies a part and fails
        code, _ = self.steps(code='mv() { case "$1" in */app.new) mkdir -p "$2/half"; return 1;; esac; command mv "$@"; }; swap_app')
        self.assertEqual((code, os.listdir(self.app)), (1, ["old"]))


if __name__ == "__main__":
    unittest.main()

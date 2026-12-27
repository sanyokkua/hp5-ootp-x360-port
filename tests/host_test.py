#!/usr/bin/python3 -IB
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""Builds the Mac host with a stand-in for the console (tests/host_stub) and runs it: the test picture, the menu's test script, a pad, the
ways to quit. Opens a window for some seconds; not part of the unit tests. What game.cpp takes from the game's other
sources stands in games/<id>/tests/host_stub/*.cpp. In a repository, after tools/build_deps.sh --sdl3-only:

    tests/host_test.py <folder for the build> [<folder of SDL3: include/, lib/>]"""
import os
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.realpath(__file__)), ".."))
sys.path.insert(0, os.path.join(ROOT, "mac"))
import xex_info  # noqa: E402


def bmp(path):
    """(width, height, a function (x, y) -> (r, g, b)) of a shot."""
    with open(path, "rb") as f:
        data = f.read()
    start, w, h = struct.unpack_from("<I", data, 10)[0], *struct.unpack_from("<ii", data, 18)
    row = lambda y: y if h < 0 else h - 1 - y  # noqa: E731
    return w, abs(h), lambda x, y: tuple(reversed(data[start + (row(y) * w + x) * 4:][:3]))


class Run:
    def __init__(self, program, game, deps, top, seconds=0, stop=None, first=None, **env):
        for name in ("home", "player/game"):
            os.makedirs(os.path.join(top, name), exist_ok=True)
        for name in ("default.xex", "image.bin", "xex_header.bin"):
            open(os.path.join(top, "player/game", name), "w").close()
        prefix = game["prefix"]
        full = dict(os.environ, HOME=os.path.join(top, "home"), X360_NO_DIALOG="1", X360_LOG_STDERR="1", DYLD_LIBRARY_PATH=os.path.join(deps, "lib"))
        full.update({prefix + "_PLAYER_DIR": os.path.join(top, "player"), prefix + "_FULLSCREEN": "0"})
        full.update({k if k.startswith(("X360_", "STUB_")) else prefix + "_" + k: v for k, v in env.items()})
        p = subprocess.Popen([program], env=full, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if stop is not None:
            time.sleep(seconds)
            if first is not None:
                p.send_signal(first)
                time.sleep(0.5)
            p.send_signal(stop)
        try:
            self.log = p.communicate(timeout=30)[0].decode()
        except subprocess.TimeoutExpired:
            p.kill()
            raise SystemExit("FAIL: it did not end\n" + p.communicate()[0].decode())
        self.code = p.returncode
        self.settings = os.path.join(top, "player/player/settings.ini")


def expect(what, ok, log=""):
    print(("ok: " if ok else "FAIL: ") + what)
    if not ok:
        sys.exit(log)


def main(argv):
    if len(argv) not in (2, 3):
        sys.exit(__doc__)
    out, deps = os.path.abspath(argv[1]), os.path.abspath(argv[2] if len(argv) == 3 else os.path.join(ROOT, "build/deps"))
    game = xex_info.games()[0]
    program = os.path.join(out, game["id"])
    stubs, own = "src/tests/host_stub", "games/%s/tests/host_stub" % game["id"]
    if os.path.isdir(os.path.join(ROOT, own)):
        stubs += " src/" + own
    os.makedirs(os.path.join(out, "gen"), exist_ok=True)
    open(os.path.join(out, "gen/ppc_recomp_shared.h"), "a").close()     # the translated program's header: empty, there is no program
    subprocess.run(["/bin/bash", os.path.join(ROOT, "mac/build_game.sh"), "compile", game["id"], os.path.join(deps, "include"),
                    os.path.join(deps, "lib"), out, program], check=True, env=dict(os.environ, X360_RUNTIME=stubs))
    top = tempfile.mkdtemp(prefix="host test ")
    try:
        shots = os.path.join(top, "shot")
        # 1. the picture; the menu changes a row; the pad reaches the game; Ctrl-C
        run = Run(program, game, deps, top, 9, signal.SIGINT, OVERLAY_SHOT=shots, SCALE="2", VOLUME="50", OVERLAY_SCRIPT=
                  "2:shot,3:open,3.4:right,3.8:down,4.2:left,4.6:shot,5:close", OVERLAY_PAD="6:south=1,6.6:south=0")
        expect("quits by a signal, in order", run.code == 0 and run.log.index("game stopped") < run.log.index("sound stopped")
               < run.log.index("graphics stopped") < run.log.index("host: stopped"), run.log)
        expect("settings reach the runtime", "resolution 2x" in run.log and "volume 0.5" in run.log, run.log)
        expect("the pad reaches the game", "pad buttons 1000" in run.log and "pad buttons 0000" in run.log, run.log)
        w, h, dot = bmp(shots + "0.bmp")
        bars = [dot(w * (2 * i + 1) // 16, h // 2) for i in range(8)]
        want = [(192, 192, 192), (192, 192, 0), (0, 192, 192), (0, 192, 0), (192, 0, 192), (192, 0, 0), (0, 0, 192), (32, 32, 32)]
        expect("the picture is the game's, colour for colour", bars == want, str(bars))
        expect("the menu is over it", bmp(shots + "1.bmp")[2](w // 2, h // 2) != dot(w // 2, h // 2))
        with open(run.settings) as f:
            expect("the menu's choice is kept", "_VSYNC=0" in f.read(), run.log)
        # 2. sharpening at the game's own size, where the window makes edges soft; mute keeps the volume's row
        rows = []
        for amount in ("0", "100"):
            shot = os.path.join(top, "sharp" + amount)
            run = Run(program, game, deps, top, 4, signal.SIGINT, OVERLAY_SHOT=shot, SCALE="1", SHARPENING=amount, VOLUME="50", MUTE="1", OVERLAY_SCRIPT="2:shot")
            expect("mute is silence", run.code == 0 and "volume 0.0" in run.log and "volume 0.5" not in run.log, run.log)
            w, h, dot = bmp(shot + "0.bmp")
            rows.append([dot(x, h // 2) for x in range(w // 16, w - w // 16)])
        steps = [[[b - a for a, b in zip(r, r[1:]) if a != b] for r in ([d[i] for d in row] for i in range(3))] for row in rows]
        turns = [[sum((a > 0) != (b > 0) for a, b in zip(c, c[1:])) for c in s] for s in steps]
        if w > 1280:                                                # the window makes the edges soft: several steps each
            most = [max(abs(v) for c in s for v in c) for s in steps]
            expect("sharpening makes edges steeper (steps of %d, then %d)" % tuple(most), most[1] > most[0])
        else:
            print("skipped: sharpening's strength needs a window larger than 1280")
        expect("sharpening makes no rims and swaps no dots", turns[0] == turns[1]
               and all({f(d[i] for d in rows[0]) for f in (min, max)} == {f(d[i] for d in rows[1]) for f in (min, max)} for i in range(3)))
        # 3. other ways to end
        run = Run(program, game, deps, top, 2, signal.SIGTERM, first=signal.SIGUSR1)
        expect("quits by SIGTERM, after SIGUSR1 showed the threads", run.code == 0 and "threads: one" in run.log and "threads: two" in run.log, run.log)
        run = Run(program, game, deps, top, STUB_END_AFTER="30")
        expect("ends when the game ends", run.code == 0 and "the game ended by itself" in run.log, run.log)
        run = Run(program, game, deps, top, X360_IMAGE_DIR="/nowhere")
        expect("says when the game's files are missing", run.code == 1 and "not installed" in run.log, run.log)
    finally:
        shutil.rmtree(top)


if __name__ == "__main__":
    main(sys.argv)

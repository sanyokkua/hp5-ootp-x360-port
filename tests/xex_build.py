# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""Builds the header of a made-up default.xex, and a port's folders around it, for the tests. No game data."""
import hashlib
import json
import os
import shutil
import struct

TITLE = 0x12340001
ROOT = os.path.join(os.path.dirname(os.path.realpath(__file__)), "..")


def xex(title=TITLE, body=b"program"):
    """A file with the header entries the port reads: entry point, image base, TLS, stack size, title id."""
    entries = [(0x10100, 0x82001000), (0x10201, 0x82000000), (0x20104, 0x80), (0x20200, 0x20000), (0x40006, 0x90)]
    data = bytearray(0x200)
    struct.pack_into(">4s5I", data, 0, b"XEX2", 1, len(data), 0, 0x100, len(entries))
    for i, entry in enumerate(entries):
        struct.pack_into(">II", data, 24 + 8 * i, *entry)
    struct.pack_into(">4I", data, 0x80, 64, 0x82002000, 16, 32)
    struct.pack_into(">I", data, 0x90 + 12, title)
    struct.pack_into(">I", data, 0x104, 0x30000)
    return bytes(data) + body


def kit(folder, program, ready=True, **more):
    """bin/probe, bin/install_steps.sh, mac/ and games/one/game.json in `folder`, for a game whose default.xex is `program`."""
    os.makedirs(os.path.join(folder, "bin"))
    os.makedirs(os.path.join(folder, "games", "one"))
    shutil.copy(os.path.join(ROOT, "installer", "probe.py"), os.path.join(folder, "bin", "probe"))
    shutil.copy(os.path.join(ROOT, "installer", "install_steps.sh"), os.path.join(folder, "bin", "install_steps.sh"))
    shutil.copytree(os.path.join(ROOT, "mac"), os.path.join(folder, "mac"))
    game = {"id": "one", "title": "Game One", "prefix": "ONE", "ready": ready, "not_ready_message": "Not yet.",
            "xex": {"title_id": "0x%08X" % TITLE, "sha256": hashlib.sha256(program).hexdigest(), "edition": "USA", "other_editions": {}},
            "frameworks": ["libSDL3.0.dylib"], "copy": ["default.xex", "Data"], "data_files": ["*.big"]}
    game["xex"].update(more)
    with open(os.path.join(folder, "games", "one", "game.json"), "w") as f:
        json.dump(game, f)
    return folder

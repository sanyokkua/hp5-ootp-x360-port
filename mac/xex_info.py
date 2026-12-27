# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""What the header of a default.xex says, and which of the port's games a default.xex is (installer/probe.py, mac/make_program.py).

The header is not encrypted: "XEX2", then u32 flags, header size, reserved, place of the security data, number of entries; each entry
a u32 key and a u32 value or place. All big-endian. A game's program is known by the SHA-256 of the whole file (games/<id>/game.json,
"xex")."""
import glob
import hashlib
import json
import os
import struct

ENTRY_POINT, IMAGE_BASE, TLS, STACK_SIZE, EXECUTION = 0x00010100, 0x00010201, 0x00020104, 0x00020200, 0x00040006


class NotXex(Exception):
    pass


def header(data):
    """The header as numbers; NotXex when `data` (at least the header) is no Xbox 360 program."""
    try:
        magic, _flags, size, _, security, count = struct.unpack_from(">4s5I", data, 0)
        if magic != b"XEX2" or size > len(data) or count > 1000:
            raise NotXex()
        entries = dict(struct.unpack_from(">II", data, 24 + 8 * i) for i in range(count))
        out = {"header_size": size, "image_size": struct.unpack_from(">I", data, security + 4)[0],
               "entry_point": entries[ENTRY_POINT], "image_base": entries[IMAGE_BASE], "stack_size": entries.get(STACK_SIZE, 0x40000),
               "title_id": struct.unpack_from(">I", data, entries[EXECUTION] + 12)[0]}
        names = ("tls_slots", "tls_data", "tls_data_size", "tls_raw_size")
        out.update(zip(names, struct.unpack_from(">4I", data, entries[TLS]) if TLS in entries else (0, 0, 0, 0)))
        return out
    except (struct.error, KeyError):
        raise NotXex()


def games():
    """The game.json of every game, by id: games/ next to this file's folder (repo: mac/ + games/; kit: kit/mac/ + kit/games/)."""
    out = []
    for path in glob.glob(os.path.join(os.path.dirname(os.path.realpath(__file__)), "..", "games", "*", "game.json")):
        with open(path, encoding="utf-8") as f:
            out.append(json.load(f))
    return sorted(out, key=lambda g: g["id"])


def identify(data, known):
    """(answer, game, edition) for the bytes of a default.xex. answer: ok, other_edition, other_game, not_xex. edition: the name of a
    known one, "" for an unknown."""
    try:
        title = header(data)["title_id"]
    except NotXex:
        return "not_xex", None, ""
    game = next((g for g in known if int(g["xex"]["title_id"], 16) == title), None)
    if game is None:
        return "other_game", None, ""
    digest = hashlib.sha256(data).hexdigest()
    if digest == game["xex"]["sha256"]:
        return "ok", game, game["xex"]["edition"]
    return "other_edition", game, game["xex"].get("other_editions", {}).get(digest, "")

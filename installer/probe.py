#!/usr/bin/python3 -IB
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""The port's probe: `probe <path>` reads an Xbox 360 disc image (.iso, .xiso) or a folder of the disc's files and prints one JSON
object (porting kit, docs/release-and-installer.md section 2.3). Read-only. It ships as kit/bin/probe; its helpers are in mac/ next to
its folder. The game is known by the SHA-256 of default.xex (games/<id>/game.json, "xex"; mac/xex_info.py)."""
import hashlib
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.realpath(__file__)), "..", "mac"))
import xdvdfs  # noqa: E402
import xex_info  # noqa: E402

PROGRAM = "default.xex"
MAX_PROGRAM = 64 * 1024 * 1024
NOT_IMAGE = "This is not a disc image. Choose an Xbox 360 disc image (.iso) or a folder with the disc's files."


def result(verdict, message="", **more):
    out = {"verdict": verdict, "game_id": "", "game": "", "platform": "Xbox 360", "region": "", "edition": "", "kind": "",
           "size_bytes": 0, "hash": None, "message": message, "expected": [], "missing": []}
    out.update(more)
    return out


def judge(data, top, **base):
    """data: default.xex; top: the names at the top of the disc, in lower case."""
    known = xex_info.games()
    base["hash"] = {"file": PROGRAM, "algo": "sha256", "value": hashlib.sha256(data).hexdigest()}
    answer, game, edition = xex_info.identify(data, known)
    if answer == "not_xex":
        return result("not_platform", "default.xex is not an Xbox 360 program.", **base)
    if answer == "other_game":
        return result("wrong_game", "This is an Xbox 360 game, but not one this installer supports (%s)."
                      % ", ".join(g["title"] for g in known), **base)
    base.update(game_id=game["id"], game=game["title"], edition="title " + game["xex"]["title_id"][2:].upper(),
                region=edition, expected=game["copy"], missing=[n for n in game["copy"] if n.lower() not in top])
    if answer == "other_edition":
        return result("wrong_edition", "This is %s, but %s. This installer needs the %s disc." %
                      (game["title"], "the %s edition" % edition if edition else
                       "its program is not one this installer knows: another edition, or a changed copy", game["xex"]["edition"]), **base)
    if base["missing"]:
        return result("incomplete", "This looks like %s, but %s %s missing." %
                      (game["title"], ", ".join(base["missing"]), "is" if len(base["missing"]) == 1 else "are"), **base)
    if not game["ready"]:
        return result("not_ready", game["not_ready_message"], **base)
    return result("ok", **base)


def probe_image(path):
    base = {"kind": "image", "size_bytes": os.path.getsize(path)}
    try:
        with xdvdfs.open_disc(path) as disc:
            entries = disc.walk()               # checks that every file is inside the image
            program = next((e for e in entries if e.path.lower() == PROGRAM and not e.is_dir), None)
            if program is None:
                return result("not_platform", "This disc has no default.xex: it is not an Xbox 360 game.", **base)
            if program.size > MAX_PROGRAM:
                return result("not_platform", "default.xex is too large to be a program.", **base)
            data = disc.read_file(program.path)
    except xdvdfs.DiscError as e:
        if e.not_xdvdfs:
            return result("not_platform", NOT_IMAGE, **base)
        return result("unreadable", "%s. Check that the whole image was copied." % str(e).rstrip("."), **base)
    return judge(data, {e.path.split("/")[0].lower() for e in entries}, **base)


def probe_folder(path):
    base = {"kind": "folder", "size_bytes": 0}
    for folder, dirs, files in os.walk(path):
        for name in dirs + files:
            if os.path.islink(os.path.join(folder, name)):
                return result("unreadable", "The folder holds a symbolic link (%s). Copy the real files into it and try again." % name, **base)
        base["size_bytes"] += sum(os.path.getsize(os.path.join(folder, name)) for name in files)
    top = {name.lower(): name for name in os.listdir(path)}
    if PROGRAM not in top:
        return result("not_platform", "This folder has no default.xex. Choose the folder that holds the disc's files.", **base)
    program = os.path.join(path, top[PROGRAM])
    if not os.path.isfile(program) or os.path.getsize(program) > MAX_PROGRAM:
        return result("not_platform", "default.xex is not an Xbox 360 program.", **base)
    with open(program, "rb") as f:
        return judge(f.read(), set(top), **base)


def probe(path):
    try:
        if os.path.isdir(path):
            return probe_folder(path)
        if not os.path.exists(path):
            return result("unreadable", "This could not be found. Check the path and try again.")
        return probe_image(path)
    except Exception:       # whatever a damaged file does: a plain answer
        return result("unreadable", "This could not be read. Check that you may open it and that it is not damaged.")


if __name__ == "__main__":
    print(json.dumps(probe(sys.argv[1]) if len(sys.argv) == 2 else result("unreadable", "No path was given.")))

#!/usr/bin/python3 -IB
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""Does a folder (the mounted DMG, or the packed kit) hold game code or game data?

    no_game_code.py <folder> <disc> <BUILD_DIR> [<disc> <BUILD_DIR>]...

<disc>: an image or a folder of its files; <BUILD_DIR>: where tools/build.sh built that game (gen/ and dump/).
Refused: a file named like one on the disc or like generated code (a folder may be, for the kit's own files by kit.lock); a file equal to one of the disc or of gen/; pieces of the unpacked
program's code (64 bytes every 4 KB) in any file; many names of translated functions; Python caches; this Mac's home folder."""
import fnmatch
import hashlib
import json
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.realpath(__file__)), "..")
sys.path[:0] = [os.path.join(ROOT, "mac"), os.path.join(ROOT, "tools"), os.path.join(ROOT, "installer", "dmg")]
import game_patterns  # noqa: E402
import own_icon  # noqa: E402
import xdvdfs  # noqa: E402

SMALLEST = 64               # smaller files are equal by chance
NAMES = ("*.xex", "*.xexp", "*.iso", "*.xiso", "*.bin", "*.wmv", "*.icns", "*.pyc", "ppc_recomp*", "ppc_func_mapping*", "x360_program*")
FUNCTIONS_ALLOWED = 100     # names like sub_8262E768 in one file


def raise_it(error):
    raise error


def tree(top):
    for folder, _, names in os.walk(top, onerror=raise_it):     # an unreadable folder must not pass unseen
        for name in names:
            path = os.path.join(folder, name)
            if os.path.isfile(path) and not os.path.islink(path):
                yield os.path.relpath(path, top), path


def read(path):
    with open(path, "rb") as f:
        return f.read()


def disc_files(source):
    """(path, size, a function that gives its chunks) of every file of a disc."""
    if os.path.isdir(source):
        for rel, path in tree(source):
            yield rel, os.path.getsize(path), lambda p=path: iter_file(p)
        return
    with xdvdfs.open_disc(source) as disc:
        for e in disc.walk():
            if not e.is_dir:
                yield e.path, e.size, lambda p=e.path: disc.iter_file(p, 1 << 20)


def iter_file(path):
    with open(path, "rb") as f:
        yield from iter(lambda: f.read(1 << 20), b"")


def windows(dump):
    """64-byte pieces of the program's code that hold enough different bytes to be no padding. Of its code only: its data has the tables
    every decoder of the same sound format has."""
    image, pieces = read(os.path.join(dump, "image.bin")), set()
    lines = read(os.path.join(dump, "sections.txt")).decode("ascii", "replace").splitlines()
    base = int(lines[0].split()[1], 16)
    for start, end, flags in re.findall(r"([0-9A-F]+) ([0-9A-F]+) flags (\d+)$", "\n".join(lines[1:]), re.M):
        if int(flags) & 2:                  # code
            code = image[int(start, 16) - base:int(end, 16) - base]
            pieces |= {code[i:i + 64] for i in range(0, len(code) - 64, 4096)}
    return {p for p in pieces if len(set(p)) >= 24}


def kit_files():
    """{path: git blob id} of the shared code in this port (kit.lock)."""
    try:
        return {path: entry[1] for path, entry in json.loads(read(os.path.join(ROOT, "kit.lock")))["files"].items()}
    except FileNotFoundError:
        return {}


def is_kit_file(rel, data, own):
    """Is it, by place and content, a file of the kit? Its folders may be named like the disc's (audio)."""
    blob = hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()
    return any(own.get(rel[i:]) == blob for i in [0] + [m.end() for m in re.finditer("/", rel)])


def check(top, pairs):
    """The problems of the folder `top`, each a line of text."""
    problems = []
    files = [(rel, read(path)) for rel, path in tree(top)]
    sizes = {len(data) for _, data in files}
    disc_tops, patterns = game_patterns.load(ROOT)
    refused = {t.lower() for t in disc_tops}
    known, pieces = {}, set()
    for source, build in pairs:
        for rel, size, chunks in disc_files(source):
            if size >= SMALLEST:
                refused.add(os.path.basename(rel).lower())
                if size in sizes:           # only these can be equal: a disc has gigabytes
                    h = hashlib.sha256()
                    for chunk in chunks():
                        h.update(chunk)
                    known[h.digest()] = "the disc's " + rel
        for rel, path in tree(os.path.join(build, "gen")):
            # the runtime's own header is copied there: only what is made of the program counts
            if os.path.getsize(path) >= SMALLEST and rel != "ppc_context.h":
                known[hashlib.sha256(read(path)).digest()] = "generated " + rel
        pieces |= windows(os.path.join(build, "dump"))
    own, icon = kit_files(), own_icon.find(top, ROOT)      # the installer's own icon is the only .icns that may be there
    function = re.compile(rb"sub_[0-9A-F]{8}")
    home = os.path.expanduser("~").encode()
    for rel, data in files:
        parts = [p.lower() for p in rel.split(os.sep)]
        if parts[-1] in refused or refused.intersection(parts) and not is_kit_file(rel, data, own):
            problems.append("named like a file of the disc: " + rel)
        if rel != icon and any(fnmatch.fnmatchcase(parts[-1], p.lower()) for p in NAMES + tuple(patterns)):
            problems.append("a game or generated file by name: " + rel)
        if len(data) >= SMALLEST and hashlib.sha256(data).digest() in known:
            problems.append("equal to %s: %s" % (known[hashlib.sha256(data).digest()], rel))
        if sum(p in data for p in pieces) >= 2:
            problems.append("a piece of the game's program: " + rel)
        if len(set(function.findall(data))) > FUNCTIONS_ALLOWED:
            problems.append("translated functions: " + rel)
        if home in data:
            problems.append("this Mac's home folder: " + rel)
    print("compared %d files with %d of the disc's and generated files of their sizes and %d pieces of the program"
          % (len(files), len(known), len(pieces)))
    return problems


def main(argv):
    if len(argv) < 4 or len(argv) % 2:
        sys.exit(__doc__)
    problems = check(argv[1], list(zip(argv[2::2], argv[3::2])))
    for p in problems:
        print("FAIL: " + p)
    print("no_game_code: " + ("FAILED" if problems else "PASS"))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

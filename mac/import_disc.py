#!/usr/bin/env python3
"""The installer's disc import: the game's files from the player's own disc image into the game folder.

    python3 -I import_disc.py <disc image> <game dir> <manifest_hp5.inc>

Reads the Xbox 360 (XGD2) image with xiso.py (game partition at 0xFD90000), checks default.xex's SHA-256 first, then
copies the manifest's files (runtime/install/manifest_hp5.inc: names, sizes, SHA-256) into <game dir>.part, hashing
each one as it is copied, writes the marker the game's own installer writes (runtime/install/installer.cpp WriteMarker,
which FindGameInstall requires) and renames the folder to <game dir>. The disc's other files ($SystemUpdate) are left.
Exit 0 = done; 3 = not an Xbox 360 disc; 4 = an Xbox 360 game, not Order of the Phoenix; 5 = Order of the Phoenix,
another edition; 6 = a file of the disc does not match (a bad dump).
"""
import hashlib
import os
import re
import shutil
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xiso  # noqa: E402

MARKER = ".nfsmw-install"          # runtime/install/installer.h kInstallMarker


def manifest(path):
    text = open(path).read()
    info = re.search(r'^MANIFEST_INFO\("([^"]+)", (0x[0-9A-Fa-f]+), (\d+), (\d+)ull\)', text, re.M)
    files = [(n, int(s), h) for n, s, h in re.findall(r'^MANIFEST_FILE\("([^"]+)", (\d+)ull, "([0-9a-f]{64})"\)', text, re.M)]
    if not info or len(files) != int(info.group(3)):
        raise SystemExit("import: can't read the manifest %s" % path)
    return info.group(1), int(info.group(2), 16), int(info.group(4)), files


def title_id(xex):
    """The title ID in a XEX2's execution info (optional header 0x00040006), or None."""
    try:
        if xex[:4] != b"XEX2":
            return None
        count = struct.unpack_from(">I", xex, 0x14)[0]
        for i in range(count):
            key, value = struct.unpack_from(">II", xex, 0x18 + i * 8)
            if key == 0x00040006:
                return struct.unpack_from(">I", xex, value + 12)[0]
    except struct.error:
        pass
    return None


def copy(f, base, start, length, target):
    """Copies one file out of the image, returning its SHA-256."""
    h = hashlib.sha256()
    f.seek(base + start * xiso.SECTOR)
    with open(target, "wb") as o:
        left = length
        while left:
            chunk = f.read(min(left, 4 << 20))
            if not chunk:
                raise IOError("short read in %s" % target)
            h.update(chunk)
            o.write(chunk)
            left -= len(chunk)
    return h.hexdigest()


def main():
    iso, dest, man = sys.argv[1], sys.argv[2], sys.argv[3]
    version, tid, total, files = manifest(man)
    print("import: %s -> %s" % (iso, dest), flush=True)
    try:
        ents, base = xiso.entries(iso)
    except (ValueError, struct.error, OSError):
        print("import: not an Xbox 360 disc image", flush=True)
        return 3
    on_disc = {p.lower(): (p, s, n) for p, s, n in ents if s is not None}
    if "default.xex" not in on_disc:
        print("import: no default.xex: not an Xbox 360 game", flush=True)
        return 3
    tmp = dest + ".part"
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    want = {n: (s, h) for n, s, h in files}
    order = ["default.xex"] + [n for n, _, _ in files if n != "default.xex"]   # the executable first: fail fast
    copied = 0
    with open(iso, "rb") as f:
        for name in order:
            size, sha = want[name]
            entry = on_disc.get(name.lower())
            if entry is None or entry[2] != size and name != "default.xex":
                shutil.rmtree(tmp, ignore_errors=True)
                print("import: %s is missing or has the wrong size: a bad dump" % name, flush=True)
                return 6
            got = copy(f, base, entry[1], entry[2], os.path.join(tmp, name))
            if name == "default.xex" and got != sha:
                with open(os.path.join(tmp, name), "rb") as x:
                    other = title_id(x.read(64 * 1024))
                shutil.rmtree(tmp, ignore_errors=True)
                if other == tid:
                    print("import: default.xex %s: Order of the Phoenix, another edition" % got, flush=True)
                    return 5
                print("import: default.xex %s (title %s): not Order of the Phoenix" % (got, "%08X" % other if other else "?"), flush=True)
                return 4
            if got != sha:
                shutil.rmtree(tmp, ignore_errors=True)
                print("import: %s SHA-256 %s, expected %s: a bad dump" % (name, got, sha), flush=True)
                return 6
            copied += size
            print("import: %s ok (%d of %d MB)" % (name, copied >> 20, total >> 20), flush=True)
    xex_sha = want["default.xex"][1]
    with open(os.path.join(tmp, MARKER), "w") as m:
        m.write("# SpeedBreaker: a verified install of the game. Written last by the installer,\n"
                "# after every file matched the manifest; FindGameInstall() requires it.\n"
                'manifest_version = "%s"\nxex_sha256 = "%s"\nfiles = %d\nbytes = %d\n'
                'region = "usa"  # USA\n' % (version, xex_sha, len(files), total))
        m.flush()
        os.fsync(m.fileno())
    shutil.rmtree(dest, ignore_errors=True)
    os.rename(tmp, dest)
    print("import: done, %d files, %d MB, default.xex %s" % (len(files), total >> 20, xex_sha), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())

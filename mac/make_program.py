#!/usr/bin/python3 -IB
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""Writes what the runtime must know about the game's program.   make_program.py <default.xex> <folder of xexdump> <gen folder>

<gen>/x360_program.cpp   x360_program (the header's numbers), x360_imports (every kernel function and variable the program names),
                         and for each function a weak stand-in, which the runtime's own replaces: it logs its name once and answers 0
<dump>/xex_header.bin    the program's header as it is, for the calls that ask for it"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import xex_info  # noqa: E402


def imports(text):
    """[(address, name, is a function)] of xexdump's imports.txt: "<hex> __imp__Name" or "<hex> variable __imp__Name"."""
    out = []
    for line in text.splitlines():
        m = re.fullmatch(r"([0-9A-F]+) (variable )?(__imp__\w+)", line)
        if not m:
            raise ValueError("imports.txt: " + line)
        out.append((int(m.group(1), 16), m.group(3), not m.group(2)))
    return out


def program_cpp(info, names):
    functions = sorted({name for _, name, is_function in names if is_function})
    fields = ("title_id", "entry_point", "image_base", "image_size", "stack_size", "tls_slots", "tls_data", "tls_data_size", "tls_raw_size")
    out = ["// Made by mac/make_program.py from the player's default.xex.", '#include "ppc_recomp_shared.h"', '#include "x360.h"',
           '#include "host/host.h"', "",
           "const X360Program x360_program = {%s};" % ", ".join("0x%X" % info[f] for f in fields), "",
           "#define MISSING(name) PPC_WEAK_FUNC(__imp__##name) \\",
           '    { X360_LOG_ONCE("kernel", "%s is not there yet: answers 0 (first called from %08X)", #name, (uint32_t)ctx.lr); ctx.r3.u64 = 0; }']
    out += ["MISSING(%s)" % name[len("__imp__"):] for name in functions]
    out += ["", "const X360Import x360_imports[] = {"]
    out += ['    {0x%08X, "%s", %s},' % (address, name[len("__imp__"):], "(void *)" + name if is_function else "nullptr")
            for address, name, is_function in names]
    out += ["};", "const size_t x360_import_count = sizeof x360_imports / sizeof x360_imports[0];", ""]
    return "\n".join(out)


def write(path, data):
    """Only when it changed: what is made from it stays."""
    if os.path.exists(path):
        with open(path, "rb") as f:
            if f.read() == data:
                return
    with open(path, "wb") as f:
        f.write(data)


def main(argv):
    if len(argv) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    xex, dump, gen = argv[1:]
    with open(xex, "rb") as f:
        data = f.read()
    info = xex_info.header(data)
    with open(os.path.join(dump, "imports.txt"), encoding="ascii") as f:
        names = imports(f.read())
    write(os.path.join(gen, "x360_program.cpp"), program_cpp(info, names).encode())
    write(os.path.join(dump, "xex_header.bin"), data[:info["header_size"]])
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

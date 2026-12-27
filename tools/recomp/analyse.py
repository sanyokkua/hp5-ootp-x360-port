#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Finds every function and jump table of an unpacked Xbox 360 image and writes the recompiler's config.

    analyse.py <folder with image.bin, sections.txt, imports.txt> <out folder> [--hints hints.json]

The recompiler gets every start and size from here and guesses nothing itself.
hints.json (all optional): {"functions": {"0x..": size}, "starts": ["0x.."], "not_code": [["0x..", "0x.."]],
"not_starts": ["0x.."]}. Only the Python standard library is used."""
import bisect
import json
import os
import struct
import sys


def sx(v, bits):
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


class Image:
    def __init__(self, folder):
        with open(os.path.join(folder, "image.bin"), "rb") as f:
            self.data = f.read()
        lines = open(os.path.join(folder, "sections.txt"), errors="replace").read().splitlines()
        head = lines[0].split()
        self.base, self.entry = int(head[1], 16), int(head[5], 16)
        self.end = self.base + len(self.data)
        self.code, self.sections = [], []
        for line in lines[1:]:
            if " flags " not in line:
                continue
            left, flags = line.rsplit(" flags ", 1)
            name, start, end = left.rsplit(None, 2) if len(left.split()) > 2 else ("", *left.split())
            s = (name.strip(), int(start, 16), int(end, 16))
            self.sections.append(s)
            if int(flags) & 2:
                self.code.append((s[1], s[2] & ~3))
        self.imports = {}
        for line in open(os.path.join(folder, "imports.txt")):
            fields = line.split()
            if len(fields) == 2:                            # three: a variable
                self.imports[int(fields[0], 16)] = fields[1]
        self.words = {}
        for a, b in self.code:
            self.words[a] = struct.unpack(">%dI" % ((b - a) // 4), self.data[a - self.base:b - self.base])

    def section(self, name):
        return next(((a, b) for n, a, b in self.sections if n == name), None)

    def in_code(self, a):
        return any(s <= a < e for s, e in self.code)

    def code_range(self, a):
        return next(((s, e) for s, e in self.code if s <= a < e), None)

    def word(self, a):
        return struct.unpack_from(">I", self.data, a - self.base)[0]

    def u16(self, a):
        return struct.unpack_from(">H", self.data, a - self.base)[0]

    def u8(self, a):
        return self.data[a - self.base]


NOP = 0x60000000
HELPER_SHAPES = {
    # name: (first word, second word). Each helper is a run of one instruction (or a pair) per register.
    "savegprlr_14": (0xF9C1FF68, 0xF9E1FF70),
    "restgprlr_14": (0xE9C1FF68, 0xE9E1FF70),
    "savefpr_14": (0xD9CCFF70, 0xD9ECFF78),
    "restfpr_14": (0xC9CCFF70, 0xC9ECFF78),
    "savevmx_14": (0x3960FEE0, 0x7DCB61CE),
    "restvmx_14": (0x3960FEE0, 0x7DCB60CE),
    "savevmx_64": (0x3960FC00, 0x100B61CB),
    "restvmx_64": (0x3960FC00, 0x100B60CB),
}


def find_helpers(im):
    found = {}
    for start, words in im.words.items():
        for i in range(len(words) - 1):
            for name, (a, b) in HELPER_SHAPES.items():
                if words[i] == a and words[i + 1] == b:
                    found.setdefault(name, start + 4 * i)
    return found


def branch(w, a):
    """(kind, target, conditional, link) of a branch, else None. kind: rel, lr, ctr."""
    op = w >> 26
    if op == 18:
        t = sx(w & 0x3FFFFFC, 26)
        return ("rel", (t if w & 2 else a + t) & 0xFFFFFFFF, False, w & 1)
    if op == 16:
        t = sx(w & 0xFFFC, 16)
        always = ((w >> 21) & 0x14) == 0x14
        return ("rel", (t if w & 2 else a + t) & 0xFFFFFFFF, not always, w & 1)
    if op == 19:
        x = (w >> 1) & 0x3FF
        if x in (16, 528):
            always = ((w >> 21) & 0x14) == 0x14
            return ("lr" if x == 16 else "ctr", None, not always, w & 1)
    return None


def const_before(im, a, reg, limit, depth=0):
    """The constant in `reg` just before address a, formed by lis + addi/ori in the same straight run."""
    low = 0
    steps = 0
    while a > limit and steps < 24:
        a -= 4
        steps += 1
        w = im.word(a)
        op, d, ra = w >> 26, (w >> 21) & 31, (w >> 16) & 31
        if op == 15 and d == reg and ra == 0:
            return ((sx(w & 0xFFFF, 16) << 16) + low) & 0xFFFFFFFF
        if op == 14 and d == reg:
            low += sx(w & 0xFFFF, 16)
            if ra == 0:
                return low & 0xFFFFFFFF
            reg = ra
            continue
        if op == 24 and ra == reg:
            low += w & 0xFFFF
            reg = d
            continue
        if writes(w) == reg:
            if op == 31 and ((w >> 1) & 0x3FF) == 444 and d == ((w >> 11) & 31):   # mr
                reg = d
                continue
            return None
    return None


LOGIC_X = {28, 60, 124, 284, 316, 412, 444, 476, 24, 27, 536, 539, 792, 794, 824, 826, 827, 922, 954, 986, 26, 58}


def writes(w):
    """The general register an instruction writes (the ones that matter for table scans), or None."""
    op = w >> 26
    if w == NOP:                                            # its form is "ori r0,r0,0"
        return None
    if op in (7, 8, 12, 13, 14, 15, 32, 33, 34, 35, 40, 41, 42, 43):
        return (w >> 21) & 31
    if op in (20, 21, 23, 24, 25, 26, 27, 28, 29, 30):
        return (w >> 16) & 31
    if op in (58,):
        return (w >> 21) & 31
    if op == 31:
        x = (w >> 1) & 0x3FF
        if x in LOGIC_X:
            return (w >> 16) & 31
        if x in (0, 32, 4, 68, 467, 144, 146, 150, 151, 183, 214, 215, 247, 407, 439, 149, 181, 86, 54, 246, 278, 598,
                 854, 982, 1014, 662, 918, 663, 695, 727, 759, 983):
            return None
        return (w >> 21) & 31
    return None


def find_def(im, a, reg, limit, steps=40):
    while a > limit and steps:
        a -= 4
        steps -= 1
        w = im.word(a)
        if writes(w) == reg:
            return a, w
    return None, None


def index_origin(im, a, reg, limit):
    """The registers that hold the index of a table read at a, back through copies, shifts and masks, the most a mask lets through, and where the
    index was made (the limit when that is not seen)."""
    regs, most = {reg}, None
    while True:
        made, w = find_def(im, a, reg, limit)
        if made is None:
            return regs, most, limit
        a = made
        if w >> 26 == 21:                                   # rlwinm
            first, last = (w >> 6) & 31, (w >> 1) & 31
            if 0 < first <= last and most is None:
                most = (1 << (last - first + 1)) - 1
        elif not (w >> 26 == 31 and (w >> 1) & 0x3FF == 444 and (w >> 21) & 31 == (w >> 11) & 31):      # mr
            break
        reg = (w >> 21) & 31
        regs.add(reg)
    return regs, most, a


def bound_before(im, a, limit, steps=64, regs=None):
    """The largest index a compare lets through before the table read: cmplwi rX, N with a conditional branch.
    A return or a jump in between means that the compare belongs to other code; with `regs`, only compares of those registers count and
    jumps are passed."""
    seen_branch = False
    while a > limit and steps:
        a -= 4
        steps -= 1
        w = im.word(a)
        op = w >> 26
        br = branch(w, a)
        if br and not br[2] and not br[3] and not regs:
            return None, None
        if regs and op in (10, 11) and (w >> 16) & 31 not in regs:
            continue
        if op == 16 or (op == 19 and ((w >> 1) & 0x3FF) == 16):
            seen_branch = True
        elif op == 10 and seen_branch:
            return w & 0xFFFF, (w >> 16) & 31
        elif op == 11 and seen_branch:
            return max(0, sx(w & 0xFFFF, 16)), (w >> 16) & 31
    return None, None


def read_table(im, bctr, limit):
    """Targets of the jump at bctr, or None when it is not a table jump."""
    a, w = bctr, None
    for _ in range(12):
        a -= 4
        if a < limit:
            return None
        w = im.word(a)
        if (w & 0xFC1FFFFF) == 0x7C0903A6:
            break
    else:
        return None
    reg = (w >> 21) & 31
    da, dw = find_def(im, a, reg, limit)
    if da is None or dw >> 26 != 31:
        return None
    x, ra, rb = (dw >> 1) & 0x3FF, (dw >> 16) & 31, (dw >> 11) & 31
    count = None

    def entries(table, size, make, at, index):              # read at `at` with register `index`
        inline = table == bctr + 4                          # ends where its first target begins, whatever a compare says
        n, compared = (None, None) if inline else bound_before(im, bctr, max(limit, bctr - 400))
        if n is not None:
            regs, mask, made = index_origin(im, at, index, limit)
            if compared not in regs:                        # the compare is about something else
                n = mask if mask is not None else bound_before(im, bctr, max(made, bctr - 400), 100, regs)[0]
        most = (n + 1) if n is not None and n < 2048 else 2048
        out = []
        for i in range(most):
            at = table + i * size
            if at + size > im.end or (inline and at >= min((t for t in out if t > table), default=im.end)):
                break
            t = make(at)
            if t & 3 or not im.in_code(t) or abs(t - bctr) > 0x40000:
                if n is None or n >= 2048:
                    break
                continue
            out.append(t)
        return out, n is not None or inline

    if x == 23:                                             # lwzx: a table of addresses
        for r, index in ((ra, rb), (rb, ra)):
            table = const_before(im, da, r, limit)
            if table and im.base <= table < im.end:
                return entries(table, 4, im.word, da, index)
        return None
    if x == 266:                                            # add: base + offset from a byte or halfword table
        for r_base, r_off in ((ra, rb), (rb, ra)):
            base = const_before(im, da, r_base, limit)
            if base is None or not im.in_code(base):
                continue
            shift = 0
            oa, ow = find_def(im, da, r_off, limit)
            if oa is None:
                continue
            if ow >> 26 == 21:                              # rlwinm: shift of the loaded value
                shift = (ow >> 11) & 31
                oa, ow = find_def(im, oa, (ow >> 21) & 31, limit)
                if oa is None:
                    continue
            if ow >> 26 != 31:
                continue
            ox, ora, orb = (ow >> 1) & 0x3FF, (ow >> 16) & 31, (ow >> 11) & 31
            if ox not in (87, 279, 23, 343):
                continue
            for r, index in ((ora, orb), (orb, ora)):
                table = const_before(im, oa, r, limit)
                if table and im.base <= table < im.end:
                    size, get = {87: (1, im.u8), 279: (2, im.u16), 23: (4, im.word),
                                 343: (2, lambda at: sx(im.u16(at), 16))}[ox]
                    return entries(table, size, lambda at: (base + (get(at) << shift)) & 0xFFFFFFFF, oa, index)
    return None


class Analysis:
    def __init__(self, im, hints):
        self.im, self.size, self.tables, self.unbounded, self.why = im, {}, {}, [], {}
        self.hints = hints
        self.not_code = [(int(a, 16), int(b, 16)) for a, b in hints.get("not_code", [])]
        self.not_starts = {int(a, 16) for a in hints.get("not_starts", [])}
        self.helpers = find_helpers(im)
        self.pdata, self.eh_words = {}, set()
        a, b = im.section(".pdata")
        for p in range(a, b - 7, 8):
            start, info = struct.unpack_from(">II", im.data, p - im.base)
            if start and im.in_code(start):
                self.pdata[start] = ((info >> 8) & 0x3FFFFF) * 4
                if info >> 31:                              # two data words (handler, its data) stand before the function
                    self.eh_words |= {start - 8, start - 4}
        self.helper_end = {}
        for name, at in self.helpers.items():
            n = {"gprlr": 18, "fpr": 18}.get(name[4:].split("_")[0], 0)
            if name.startswith("savegpr"):
                size = 18 * 4 + 8
            elif name.startswith("restgpr"):
                size = 18 * 4 + 12
            elif "fpr" in name:
                size = 18 * 4 + 4
            else:
                size = (18 if name.endswith("14") else 64) * 8 + 4
            self.helper_end[at] = at + size

    def in_helper(self, a):
        return any(s <= a < e for s, e in self.helper_end.items())

    def excluded(self, a):
        return any(s <= a < e for s, e in self.not_code)

    def walk(self, start, stop, tables=True):
        """End of the function at start: the furthest point its own branches reach, never past `stop`."""
        im, a, far = self.im, start, start
        while a < stop:
            w = im.word(a)
            if w == 0 and a >= far:
                break
            br = branch(w, a)
            a += 4
            if br:
                kind, target, cond, link = br
                if link:
                    continue
                if kind == "rel" and start < target < stop and (cond or target <= far + 0x400):
                    if cond or target - a < 0x400:
                        far = max(far, target)
                elif kind == "ctr" and not cond:
                    t = read_table(im, a - 4, start)
                    if t and t[0]:
                        inside = [x for x in t[0] if start <= x < stop]
                        if inside:
                            far = max(far, max(inside))
                        # a table that sits in the code right after the jump
                if not cond and a > far:
                    break
        return a

    def run(self):
        im = self.im
        starts = set(self.pdata) | {im.entry}
        starts |= {int(k, 16) for k in self.hints.get("starts", [])}
        fixed = {int(k, 16): v for k, v in self.hints.get("functions", {}).items()}
        starts |= set(fixed)
        for s, words in im.words.items():
            for i, w in enumerate(words):
                if (w >> 26) == 18 and w & 1:
                    t = branch(w, s + 4 * i)[1]
                    if im.in_code(t):
                        starts.add(t)
        spans = sorted((a, a + n) for a, n in self.pdata.items())
        self.span_starts = [s for s, _ in spans]
        self.spans = spans

        def owner(a):
            i = bisect.bisect_right(self.span_starts, a) - 1
            if i >= 0 and spans[i][0] <= a < spans[i][1]:
                return spans[i]
            return None
        # Addresses of code kept as data (vtables, callbacks) or formed by lis + addi.
        for name, s, e in im.sections:
            if name in (".pdata", ".reloc", ".idata") or im.in_code(s):
                continue
            for p in range(s, (e & ~3) - 3, 4):
                v = im.word(p)
                if v & 3 == 0 and im.in_code(v) and not owner(v) and im.word(v):
                    starts.add(v)
                    self.why.setdefault(v, "data %X" % p)
        for s, words in im.words.items():
            for i, w in enumerate(words):
                if w >> 26 == 14:
                    v = const_before(im, s + 4 * i + 4, (w >> 21) & 31, max(s, s + 4 * i - 48))
                    if v and v & 3 == 0 and im.in_code(v) and not owner(v) and im.word(v):
                        starts.add(v)
                        self.why.setdefault(v, "code %X" % (s + 4 * i))
        starts = {a for a in starts if not self.in_helper(a) and a not in im.imports
                  and not self.excluded(a) and a not in self.not_starts and im.in_code(a)}
        table_targets = set()
        for s, words in im.words.items():
            for i, w in enumerate(words):
                if w == 0x4E800420:
                    a = s + 4 * i
                    o = owner(a)
                    t = read_table(im, a, o[0] if o else max(s, a - 600))
                    if t and t[0]:
                        self.tables[a] = sorted(set(t[0]))
                        table_targets |= set(t[0])
                        if not t[1]:
                            self.unbounded.append(a)
        table_targets |= {a + 4 for a in self.tables}       # a table right behind its jump
        starts -= {t for t in table_targets if t not in self.pdata and t in self.why}
        # Fill the gaps between known starts.
        size = {}
        for s, e in im.code:
            order = sorted(a for a in starts if s <= a < e)
            a, i = s, 0
            while a < e:
                while i < len(order) and order[i] < a:
                    i += 1
                if a in im.imports:
                    a += 16
                    continue
                if a in self.helper_end:
                    a = self.helper_end[a]
                    continue
                skip = next((q for p, q in self.not_code if p <= a < q), None)
                if skip:
                    a = skip
                    continue
                if a in self.eh_words or (im.word(a) in (0, NOP) and a not in starts):
                    a += 4
                    continue
                if a in fixed:
                    size[a] = fixed[a]
                elif a in self.pdata:
                    size[a] = self.pdata[a]
                else:
                    j = bisect.bisect_right(order, a)
                    stop = order[j] if j < len(order) else e
                    stop = min([stop] + [h for h in self.helper_end if h > a] + [x for x in im.imports if x > a and x < stop])
                    size[a] = self.walk(a, stop) - a
                a += size[a]
        # A start in the middle of a straight run cut the function before it short: that one runs on into the next.
        self.joined = 0
        for f in sorted(size, reverse=True):
            if f in self.pdata or f in fixed:
                continue
            last = f + size[f] - 4
            br = branch(im.word(last), last)
            n = size.get(last + 4)
            if n and not (br and not br[2] and not br[3]) and im.word(last):
                size[f] += n
                self.joined += 1
        # Every branch that leaves its function needs a function at its target.
        work = list(size)
        added = 0
        while work:
            f = work.pop()
            n = size[f]
            for a in range(f, f + n, 4):
                br = branch(im.word(a), a)
                outs = []
                if br and br[0] == "rel":
                    outs = [br[1]]
                elif a in self.tables:
                    outs = [t for t in self.tables[a] if not f <= t < f + n]
                for t in outs:
                    if (f <= t < f + n and not (br[3] and br[0] == "rel")) or t in size or not im.in_code(t) \
                            or t in im.imports or self.in_helper(t) or self.excluded(t):
                        continue
                    o = owner(t)
                    end = o[1] if o else self.walk(t, self.im.code_range(t)[1])
                    size[t] = max(4, end - t)
                    self.why[t] = "branch %X" % a
                    work.append(t)
                    added += 1
        self.size, self.added = size, added
        return self


def write_config(an, im, out):
    """functions.toml holds only what .pdata does not say; the rest of the config is the port's own file."""
    with open(os.path.join(out, "functions.toml"), "w") as f:
        f.write("# Made by analyse.py: addresses and sizes only.\n")
        for name, at in sorted(an.helpers.items()):
            f.write("%s_address = 0x%X\n" % (name, at))
        f.write("functions = [\n")
        for a in sorted(an.size):
            if an.pdata.get(a) != an.size[a]:
                f.write("{address=0x%X,size=0x%X},\n" % (a, an.size[a]))
        f.write("]\n")
    with open(os.path.join(out, "tables.toml"), "w") as f:
        f.write("# Made by analyse.py: jump targets by the address of the bctr.\n")
        for a in sorted(an.tables):
            f.write("[[switch]]\nbase = 0x%X\nr = 0\nlabels = [%s]\n" % (a, ", ".join("0x%X" % t for t in an.tables[a])))


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    hints = {}
    if "--hints" in sys.argv:
        hints = json.load(open(sys.argv[sys.argv.index("--hints") + 1]))
        args.remove(sys.argv[sys.argv.index("--hints") + 1])
    im = Image(args[0])
    an = Analysis(im, hints).run()
    out = args[1]
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, "functions.txt"), "w") as f:
        for a in sorted(an.size):
            if a not in an.pdata or an.pdata[a] != an.size[a]:
                f.write("%08X %X %s\n" % (a, an.size[a], an.why.get(a, "")))
    with open(os.path.join(out, "tables.txt"), "w") as f:
        for a in sorted(an.tables):
            f.write("%08X %s\n" % (a, " ".join("%X" % t for t in an.tables[a])))
    write_config(an, im, out)
    print("helpers:", {k: "%X" % v for k, v in sorted(an.helpers.items())})
    print("functions: %d (pdata %d, found %d, secondary entries %d), tables %d (no bound: %d)" % (
        len(an.size), len(an.pdata), len(an.size) - len(an.pdata), an.added, len(an.tables), len(an.unbounded)))
    left = [a for s, w in im.words.items() for a in range(s, s + 4 * len(w), 4)
            if im.word(a) == 0x4E800420 and a not in an.tables]
    print("bctr without a table:", len(left))


if __name__ == "__main__":
    main()

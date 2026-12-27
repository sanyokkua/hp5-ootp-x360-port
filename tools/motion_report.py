#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""Does the world move evenly? Reads the log of a run with X360_MOTION_LOG=1.

    tools/motion_report.py <log> [--steps N] [--from S] [--to S] [--piece S]

For each piece of the run (default 10 s) and for all of it: the game's pictures while the car moved and how many of them had fewer or
more world steps than N (default 1: a world of 60 steps a second at 60 pictures; 2 at 30). When the window was seen: how many of those
pictures never reached the screen, and how many stayed another time than usual. Good: all near 0 %."""
import argparse
import collections
import re
import statistics

MADE = re.compile(r"\[\s*([\d.]+)\] motion\s+picture (\d+): (\d+) steps, moved (-?[\d.]+)")
SHOWN = re.compile(r"motion\s+shown (\d+) after ([\d.]+) ms")


def parse(lines):
    """[(seconds, number, steps, moved, ms on the screen before it or None)]"""
    made, shown = [], {}
    for line in lines:
        if m := MADE.search(line):
            made.append((float(m[1]), int(m[2]), int(m[3]), float(m[4])))
        elif m := SHOWN.search(line):
            shown[int(m[1])] = float(m[2])
    return [r + (shown.get(r[1]),) for r in made]


def summary(rows, steps):
    """None when nothing moved. A picture counts when most of its neighbours moved: a standing car or a pause is no fault."""
    kept = [r for i, r in enumerate(rows) if sum(n[3] > 0.01 for n in rows[max(0, i - 2):i + 3]) >= 3]
    if not kept:
        return None
    times = [r[4] for r in kept if r[4] is not None and r[4] < 100]
    s = {"pictures": len(kept), "fewer": sum(r[2] < steps for r in kept), "more": sum(r[2] > steps for r in kept),
         "counts": collections.Counter(r[2] for r in kept), "shown": len(times)}
    if times:
        s["usual"] = statistics.median(times)
        s["uneven"] = sum(abs(t - s["usual"]) > 2.5 for t in times)
    return s


def text(s):
    def part(v, n):
        return "%d (%.1f %%)" % (v, 100 * v / n)
    n = s["pictures"]
    line = "%5d pictures | too few steps %s | too many %s" % (n, part(s["fewer"], n), part(s["more"], n))
    if not s["shown"]:
        return line + " | window not seen"
    return line + " | not shown %s | usual time %.1f ms, another %s" % (part(n - s["shown"], n), s["usual"], part(s["uneven"], s["shown"]))


def main():
    a = argparse.ArgumentParser()
    a.add_argument("log")
    a.add_argument("--steps", type=int, default=1)
    a.add_argument("--from", dest="start", type=float, default=0)
    a.add_argument("--to", type=float, default=1e9)
    a.add_argument("--piece", type=float, default=10)
    o = a.parse_args()
    with open(o.log, errors="replace") as f:
        rows = [r for r in parse(f) if o.start <= r[0] < o.to]
    pieces = collections.defaultdict(list)
    for r in rows:
        pieces[int(r[0] // o.piece)].append(r)
    for k in sorted(pieces):
        if s := summary(pieces[k], o.steps):
            print("%6.0f s %s" % (k * o.piece, text(s)))
    s = summary(rows, o.steps)
    if not s:
        raise SystemExit("no picture with movement in this log")
    print("   all   " + text(s))
    print("steps per picture: " + ", ".join("%d: %d" % c for c in sorted(s["counts"].items())))


if __name__ == "__main__":
    main()

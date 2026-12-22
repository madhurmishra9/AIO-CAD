#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Finds an on-screen element in a `uiautomator dump` by its label and prints its centre "x y".
Flutter exposes its semantics tree to UiAutomator, so a button's text or tooltip shows up as the
node's text or content-desc (one label per line). A label matches if one of those lines equals it.
Usage: android_find.py DUMP.xml LABEL   Exit 0 and print "x y" if found, 1 if not, 2 on a bad file.
Standard library only.
"""
import re
import sys
import xml.etree.ElementTree as ET


def find(path, label):
    root = ET.parse(path).getroot()
    for node in root.iter("node"):
        lines = []
        for attr in ("text", "content-desc"):
            lines += [line.strip() for line in (node.get(attr) or "").splitlines()]
        if label in lines:
            m = re.fullmatch(r"\[(\d+),(\d+)\]\[(\d+),(\d+)\]", node.get("bounds", ""))
            if m:
                x0, y0, x1, y1 = map(int, m.groups())
                if x1 > x0 and y1 > y0:
                    return (x0 + x1) // 2, (y0 + y1) // 2
    return None


def main(argv):
    if len(argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    try:
        hit = find(argv[1], argv[2])
    except (OSError, ET.ParseError) as e:
        print(f"{argv[1]}: {e}", file=sys.stderr)
        return 2
    if hit is None:
        print(f"{argv[2]!r} not on screen", file=sys.stderr)
        return 1
    print(f"{hit[0]} {hit[1]}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

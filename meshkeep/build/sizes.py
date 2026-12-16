#!/usr/bin/env python3
"""Flash and RAM the Meshkeep core adds, from PlatformIO build logs.

  sizes.py record BASE_ENV BASE_LOG ENV LOG   prints one JSON record
  sizes.py table DIR                          prints a markdown table of DIR/*.json

The figures are PlatformIO's size check: flash used against the app region
(the app partition on ESP32), RAM is static .data and .bss against the
board's RAM. Heap the core takes at run time is not in them.
"""

import glob
import json
import os
import re
import sys

LINE = re.compile(r"^(RAM|Flash):.*used (\d+) bytes from (\d+) bytes", re.M)


def parse(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    out = {}
    for kind, used, cap in LINE.findall(text):
        out[kind.lower()] = {"used": int(used), "cap": int(cap)}
    if "flash" not in out or "ram" not in out:
        sys.exit("sizes: no RAM and Flash lines in %s" % path)
    return out


def kb(n):
    return "%.1f" % (n / 1024.0)


def table(directory):
    rows = []
    for path in sorted(glob.glob(os.path.join(directory, "*.json"))):
        with open(path, encoding="utf-8") as f:
            rows.append(json.load(f))
    print("| Env | Base | Flash base KB | Flash added KB | Flash free after KB (of KB) | RAM base KB | RAM added KB | RAM free after KB (of KB) |")
    print("|---|---|---|---|---|---|---|---|")
    for r in rows:
        b, m = r["base_sizes"], r["sizes"]
        print("| %s | %s | %s | %s | %s (%s) | %s | %s | %s (%s) |" % (
            r["env"], r["base"],
            kb(b["flash"]["used"]), kb(m["flash"]["used"] - b["flash"]["used"]),
            kb(m["flash"]["cap"] - m["flash"]["used"]), kb(m["flash"]["cap"]),
            kb(b["ram"]["used"]), kb(m["ram"]["used"] - b["ram"]["used"]),
            kb(m["ram"]["cap"] - m["ram"]["used"]), kb(m["ram"]["cap"]),
        ))


def main(argv):
    if len(argv) == 6 and argv[1] == "record":
        print(json.dumps({
            "base": argv[2], "base_sizes": parse(argv[3]),
            "env": argv[4], "sizes": parse(argv[5]),
        }))
    elif len(argv) == 3 and argv[1] == "table":
        table(argv[2])
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv)

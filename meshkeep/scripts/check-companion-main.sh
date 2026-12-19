#!/bin/sh
# Meshkeep companion main.cpp copy check (meshkeep-spec#323): every line by
# which meshkeep/companion/main.cpp differs from
# examples/companion_radio/main.cpp must be marked "Meshkeep:". A deletion
# with no marked replacement line fails, even inside a block with marked
# additions.
set -eu

root=$(cd "$(dirname "$0")/../.." && pwd)
up="$root/examples/companion_radio/main.cpp"
mine="$root/meshkeep/companion/main.cpp"

if [ ! -f "$up" ]; then
  echo "check-companion-main: missing $up" >&2
  exit 1
fi
if [ ! -f "$mine" ]; then
  echo "check-companion-main: missing $mine" >&2
  exit 1
fi

python3 - "$up" "$mine" <<'PY'
import difflib
import sys

up_path, mine_path = sys.argv[1], sys.argv[2]
with open(up_path, encoding="utf-8") as f:
    old = f.read().splitlines()
with open(mine_path, encoding="utf-8") as f:
    new = f.read().splitlines()

sm = difflib.SequenceMatcher(None, old, new, autojunk=False)
added = removed = unmarked = 0
for tag, i1, i2, j1, j2 in sm.get_opcodes():
    if tag == "equal":
        continue
    if tag == "delete":
        removed += i2 - i1
        for k in range(i1, i2):
            print("check-companion-main: unmarked deletion at upstream line %d: %s" % (k + 1, old[k]),
                  file=sys.stderr)
            unmarked += 1
        continue
    if tag == "insert":
        added += j2 - j1
        for k, line in enumerate(new[j1:j2], start=j1 + 1):
            if "Meshkeep:" not in line:
                print("check-companion-main: added line %d is not marked Meshkeep: %s" % (k, line),
                      file=sys.stderr)
                unmarked += 1
        continue
    if tag == "replace":
        old_lines = i2 - i1
        new_lines = j2 - j1
        removed += old_lines
        added += new_lines
        marked = 0
        for k, line in enumerate(new[j1:j2], start=j1 + 1):
            if "Meshkeep:" in line:
                marked += 1
            else:
                print("check-companion-main: added line %d is not marked Meshkeep: %s" % (k, line),
                      file=sys.stderr)
                unmarked += 1
        if marked < old_lines:
            for k in range(i1, i2):
                print("check-companion-main: unmarked deletion at upstream line %d: %s" % (k + 1, old[k]),
                      file=sys.stderr)
            unmarked += old_lines - marked

if unmarked:
    print("check-companion-main: FAILED", file=sys.stderr)
    sys.exit(1)
if added == 0:
    print("check-companion-main: FAILED: no differences from examples/companion_radio/main.cpp", file=sys.stderr)
    sys.exit(2)
print("check-companion-main: %d line(s) added, %d line(s) removed, all changes marked Meshkeep:" % (added, removed))
print("check-companion-main: passed")
PY

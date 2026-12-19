#!/bin/sh
# Meshkeep companion main.cpp copy check (meshkeep-spec#323): every line by
# which meshkeep/companion/main.cpp differs from
# examples/companion_radio/main.cpp must be marked "Meshkeep:".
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

tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT
diff -u "$up" "$mine" > "$tmp" || true

added=0
removed=0
unmarked=0
# A hunk that deletes an upstream line must also add a marked line: a pure
# deletion has nothing marked to explain it.
hunk_changed=0
hunk_marked=0
flush_hunk() {
  if [ "$hunk_changed" -ne 0 ] && [ "$hunk_marked" -eq 0 ]; then
    echo "check-companion-main: change without a Meshkeep:-marked line" >&2
    unmarked=$((unmarked + 1))
  fi
  hunk_changed=0
  hunk_marked=0
}

while IFS= read -r line; do
  case "$line" in
    '@@'*)
      flush_hunk
      ;;
    '+++'*|'---'*)
      ;;
    '+'*)
      content=${line#+}
      added=$((added + 1))
      hunk_changed=1
      case "$content" in
        *'Meshkeep:'*) hunk_marked=1 ;;
        *)
          echo "check-companion-main: added line is not marked Meshkeep: $content" >&2
          unmarked=$((unmarked + 1))
          ;;
      esac
      ;;
    '-'*)
      removed=$((removed + 1))
      hunk_changed=1
      ;;
  esac
done < "$tmp"
flush_hunk

if [ "$unmarked" -ne 0 ]; then
  echo "check-companion-main: FAILED" >&2
  exit 1
fi
if [ "$added" -eq 0 ]; then
  echo "check-companion-main: FAILED: no differences from examples/companion_radio/main.cpp" >&2
  exit 1
fi
echo "check-companion-main: $added line(s) added, $removed line(s) removed, all changes marked Meshkeep:"
echo "check-companion-main: passed"

#!/bin/sh
# Stock companion for the bench (meshkeep-spec#281): meshcore-dev at a2921870
# with the bench radio settings as build flags, plus stock-companion-bench.patch
# so stored prefs cannot override them (nRF52 cannot always be erased). Builds
# Wio Tracker L1 by default. Never flash from here.
#
#   meshkeep/bench/build-stock-companion.sh [env]      # from a checkout of this repository
#
# Output: the build tree's .pio/build/<env>/ under the printed directory.
set -e
env="${1:-WioTrackerL1_companion_radio_usb}"
commit=a2921870
here=$(cd "$(dirname "$0")" && pwd)
repo=$(git -C "$here" rev-parse --show-toplevel)
dir=$(mktemp -d)
# The fork carries upstream's history, so the commit is already here.
git -C "$repo" worktree add --detach "$dir/src" "$commit"
cd "$dir/src"
git apply "$here/stock-companion-bench.patch"
# Same flags as [meshkeep_bench] in meshkeep/platformio.ini (as the host test reads them),
# appended after the env's own so they win.
flags=$(sed -n '/^\[meshkeep_bench\]/,/^$/p' "$repo/meshkeep/platformio.ini" | sed -n 's/^  \(-D [A-Z_]*=[-0-9.]*\)$/  \1/p')
cat > meshkeep-bench.ini <<INI
[platformio]
extra_configs = platformio.ini

[env:stock_bench]
extends = env:$env
build_flags =
  \${env:$env.build_flags}
  -D MESHKEEP_BENCH=1
$flags
INI
pio run -c meshkeep-bench.ini -e stock_bench
echo "built in $dir/src/.pio/build/stock_bench (remove with: git -C $repo worktree remove --force $dir/src)"

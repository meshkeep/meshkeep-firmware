#!/bin/sh
# Host tests of the depot glue, the bench settings, the WiFi logic and the /mk WebSocket rules. From the repository root: meshkeep/test/run.sh
set -e
out=$(mktemp -d)
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/depot -I meshkeep/core/crates/meshkeep-ffi/include \
  meshkeep/depot/glue.cpp meshkeep/test/glue_test.cpp -o "$out/glue_test"
"$out/glue_test"
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/wifi \
  meshkeep/wifi/ap_password.cpp meshkeep/wifi/policy.cpp meshkeep/test/wifi_test.cpp -o "$out/wifi_test"
"$out/wifi_test"
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/web meshkeep/web/ws.cpp meshkeep/test/web_test.cpp -o "$out/web_test"
"$out/web_test"
python3 meshkeep/web/tools/embed.py --check
# Bench images: the flags are the ones [meshkeep_bench] gives the bench envs.
bench_flags=$(sed -n '/^\[meshkeep_bench\]/,/^$/p' meshkeep/platformio.ini | sed -n 's/^  \(-D [A-Z_]*=[-0-9.]*\)$/\1/p')
c++ -std=c++11 -Wall -Wextra -Werror $bench_flags -I meshkeep/depot meshkeep/test/bench_test.cpp -o "$out/bench_test"
"$out/bench_test"
# A bench image refuses a release build.
if c++ -std=c++11 -fsyntax-only $bench_flags -D MESHKEEP_RELEASE=1 -I meshkeep/depot meshkeep/test/bench_test.cpp 2>/dev/null; then
  echo "FAIL: bench.h accepted MESHKEEP_RELEASE"
  exit 1
fi
rm -rf "$out"

#!/bin/sh
# Host tests of the depot and companion glue, the shared platform and record code, the bench settings, the WiFi logic and the /mk WebSocket rules. From the repository root: meshkeep/test/run.sh
set -e
out=$(mktemp -d)
python3 meshkeep/build/check_entropy.py
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/depot -I meshkeep/core/crates/meshkeep-ffi/include \
  meshkeep/depot/glue.cpp meshkeep/test/glue_test.cpp -o "$out/glue_test"
"$out/glue_test"
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/companion -I meshkeep/core/crates/meshkeep-ffi/include \
  meshkeep/companion/tap.cpp meshkeep/companion/clock.cpp meshkeep/test/companion_test.cpp -o "$out/companion_test"
"$out/companion_test"
c++ -std=c++11 -Wall -Wextra -Werror -D MK_PLATFORM_HOST -I meshkeep/common \
  meshkeep/common/platform.cpp meshkeep/test/platform_test.cpp -o "$out/platform_test"
"$out/platform_test"
c++ -std=c++11 -Wall -Wextra -Werror -D MK_PLATFORM_HOST -I meshkeep/common -I meshkeep/depot \
  -I meshkeep/core/crates/meshkeep-ffi/include \
  meshkeep/common/platform.cpp meshkeep/common/records.cpp meshkeep/depot/glue.cpp \
  meshkeep/test/records_test.cpp -o "$out/records_test"
"$out/records_test"
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/wifi \
  meshkeep/wifi/ap_password.cpp meshkeep/wifi/policy.cpp meshkeep/test/wifi_test.cpp -o "$out/wifi_test"
"$out/wifi_test"
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/web meshkeep/web/ws.cpp meshkeep/test/web_test.cpp -o "$out/web_test"
"$out/web_test"
# The asset table generated from assets.py's FILES list, with dummy bytes.
python3 - "$out" <<'PY'
import os
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.getcwd(), "meshkeep", "web", "tools"))
import assets

fake = b"\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\x03\x03\x00\x00\x00\x00\x00\x00\x00\x00\x00"
with open(os.path.join(sys.argv[1], "page_gz.h"), "w") as f:
    f.write(assets.header({name: fake for name, *_ in assets.FILES}))
PY
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/web -I "$out" meshkeep/web/page.cpp meshkeep/test/page_test.cpp -o "$out/page_test"
"$out/page_test"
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

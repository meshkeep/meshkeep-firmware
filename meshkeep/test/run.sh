#!/bin/sh
# Host tests of the depot glue, the WiFi logic and the /mk WebSocket rules. From the repository root: meshkeep/test/run.sh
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
rm -rf "$out"

#!/bin/sh
# Host tests of the depot glue and the WiFi logic. From the repository root: meshkeep/test/run.sh
set -e
out=$(mktemp -d)
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/depot -I meshkeep/core/crates/meshkeep-ffi/include \
  meshkeep/depot/glue.cpp meshkeep/test/glue_test.cpp -o "$out/glue_test"
"$out/glue_test"
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/wifi \
  meshkeep/wifi/ap_password.cpp meshkeep/wifi/policy.cpp meshkeep/test/wifi_test.cpp -o "$out/wifi_test"
"$out/wifi_test"
rm -rf "$out"

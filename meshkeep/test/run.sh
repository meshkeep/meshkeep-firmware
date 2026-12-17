#!/bin/sh
# Host test of the depot glue. From the repository root: meshkeep/test/run.sh
set -e
out=$(mktemp -d)
c++ -std=c++11 -Wall -Wextra -Werror -I meshkeep/depot -I meshkeep/core/crates/meshkeep-ffi/include \
  meshkeep/depot/glue.cpp meshkeep/test/glue_test.cpp -o "$out/glue_test"
"$out/glue_test"
rm -rf "$out"

#!/bin/sh
# Browser tests of the depot page (meshkeep-spec#82). From the repository root:
#   meshkeep/web/test/run.sh [playwright args]
# Builds the page (meshkeep/web/tools/assets.py) and the test server
# (mkpage-test, meshkeep-core crates/meshkeep-pagetest) from meshkeep/core,
# then runs the QR encoder's node tests (qr.test.js) and Playwright with its
# pinned Chromium headless shell. Needs Node, the wasm32 target and
# wasm-bindgen-cli (see assets.py).
set -e
here=meshkeep/web/test
out=.pio/meshkeep-web-test
python3 meshkeep/web/tools/assets.py "$out/page"
CARGO_TARGET_DIR="$PWD/$out/target" cargo build --locked --manifest-path meshkeep/core/Cargo.toml -p meshkeep-pagetest
cd "$here"
[ -d node_modules ] || npm ci --no-audit --no-fund
node --test qr.test.js
MKPAGE_ASSETS="$OLDPWD/$out/page" MKPAGE_SERVER="$OLDPWD/$out/target/debug/mkpage-test" npx playwright test "$@"

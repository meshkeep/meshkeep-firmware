# PlatformIO pre-script for ESP32 depot envs (meshkeep-spec#82): builds the
# web page with meshkeep/web/tools/assets.py into the env's build dir, which
# gzips it, checks the 256 KB budget and prints the sizes, and puts the
# generated page_gz.h on the include path for meshkeep/web/server.cpp.

import os
import sys

Import("env")  # noqa: F821  (PlatformIO injects Import)

project = env.subst("$PROJECT_DIR")  # noqa: F821
sys.dont_write_bytecode = True  # no __pycache__ in the source tree
sys.path.insert(0, os.path.join(project, "meshkeep", "web", "tools"))
import assets  # noqa: E402

out = os.path.join(env.subst("$PROJECT_BUILD_DIR"), env.subst("$PIOENV"), "meshkeep-web")  # noqa: F821
# One Rust target dir for every env: the page is the same in all of them.
work = os.path.join(env.subst("$PROJECT_BUILD_DIR"), "meshkeep-wasm")  # noqa: F821
try:
    assets.build(out, work)
except assets.Failed as e:
    sys.stderr.write("meshkeep: %s\n" % e)
    env.Exit(1)  # noqa: F821
env.Append(CPPPATH=[out])  # noqa: F821

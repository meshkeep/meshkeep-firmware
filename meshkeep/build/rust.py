# PlatformIO pre-script: builds meshkeep-ffi from the meshkeep/core submodule
# for this env's target and links the static library.
#
#   nRF52    thumbv7em-none-eabihf     rustup toolchain 1.93.1
#   ESP32-S3 xtensa-esp32s3-none-elf   Espressif toolchain "esp" (espup), -Zbuild-std
#
# MESHKEEP_RUST_TOOLCHAIN overrides the rustup toolchain name.

import os
import subprocess
import sys

Import("env")  # noqa: F821  (PlatformIO injects Import)

TARGETS = {
    "nordicnrf52": ("thumbv7em-none-eabihf", "1.93.1", []),
    "esp32s3": ("xtensa-esp32s3-none-elf", "esp", ["-Zbuild-std=core,alloc"]),
}

# setup()'s symbol, which meshkeep/src/boot.cpp wraps: the nRF52 core declares
# it extern "C", the ESP32 core as C++.
SETUP = {"nordicnrf52": "setup", "esp32s3": "_Z5setupv"}


def fail(msg):
    sys.stderr.write("meshkeep: %s\n" % msg)
    env.Exit(1)  # noqa: F821


project = env.subst("$PROJECT_DIR")  # noqa: F821
core = os.path.join(project, "meshkeep", "core")
if not os.path.isfile(os.path.join(core, "Cargo.toml")):
    fail("meshkeep/core is empty. Run: git submodule update --init meshkeep/core")

platform = env.PioPlatform().name  # noqa: F821
key = platform
if platform == "espressif32":
    key = env.BoardConfig().get("build.mcu", "")  # noqa: F821
if key not in TARGETS:
    fail("no Rust target for %s" % key)
target, toolchain, extra = TARGETS[key]
toolchain = os.environ.get("MESHKEEP_RUST_TOOLCHAIN", toolchain)

# One target dir per Rust target, shared by every env that uses it.
target_dir = os.path.join(env.subst("$PROJECT_BUILD_DIR"), "meshkeep-rust")  # noqa: F821
cmd = [
    "cargo", "+" + toolchain, "build",
    "--manifest-path", os.path.join(core, "Cargo.toml"),
    "-p", "meshkeep-ffi",
    "--profile", "firmware",
    "--target", target,
    "--locked",
] + extra
print("meshkeep: " + " ".join(cmd))
child_env = dict(os.environ, CARGO_TARGET_DIR=target_dir)
if subprocess.call(cmd, env=child_env) != 0:
    fail("cargo build of meshkeep-ffi failed")

lib_dir = os.path.join(target_dir, target, "firmware")
lib = os.path.join(lib_dir, "libmeshkeep_ffi.a")
env.Append(LIBPATH=[lib_dir], LIBS=["meshkeep_ffi"])  # noqa: F821
env.Append(LINKFLAGS=["-Wl,--wrap=" + SETUP[key]])  # noqa: F821
elf = os.path.join("$BUILD_DIR", "${PROGNAME}.elf")
# Relink when the library changes.
env.Depends(elf, lib)  # noqa: F821


# A wrap that matches nothing links cleanly and drops the probe and the core,
# so check the image has both.
def check_linked(target, source, env):
    nm = env.subst("$CC").replace("gcc", "nm")
    out = subprocess.run([nm, str(target[0])], capture_output=True, text=True, check=True).stdout
    names = {line.split()[-1] for line in out.splitlines() if line.strip()}
    for want in ("__wrap_" + SETUP[key], "mk_init"):
        if want not in names:
            sys.stderr.write("meshkeep: %s is not in the image\n" % want)
            env.Exit(1)
    print("meshkeep: probe and core linked")


env.AddPostAction(elf, check_linked)  # noqa: F821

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
# Relink when the library changes.
env.Depends(os.path.join("$BUILD_DIR", "${PROGNAME}.elf"), lib)  # noqa: F821

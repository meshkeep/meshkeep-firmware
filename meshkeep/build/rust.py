# PlatformIO pre-script: builds meshkeep-ffi from the meshkeep/core submodule
# for this env's target and links the static library.
#
#   nRF52    thumbv7em-none-eabihf     rustup toolchain 1.93.1
#   ESP32-S3 xtensa-esp32s3-none-elf   Espressif toolchain "esp" 1.93.0.0 (espup), -Zbuild-std
#
# The toolchain's rustc must report the pinned version. MESHKEEP_RUST_TOOLCHAIN
# overrides the rustup toolchain name and skips the version check.
#
# Envs with custom_meshkeep_probe = yes also wrap setup() for the boot probe
# and check that the probe and the core are in the image.

import os
import subprocess
import sys

Import("env")  # noqa: F821  (PlatformIO injects Import)

# key: (target, rustup toolchain, rustc version it must report, extra cargo args)
TARGETS = {
    # No NOR journal on nRF52: its journal is files, and the app region has no room for the code.
    "nordicnrf52": ("thumbv7em-none-eabihf", "1.93.1", "1.93.1", ["--no-default-features"]),
    "esp32s3": ("xtensa-esp32s3-none-elf", "esp", "1.93.0", ["-Zbuild-std=core,alloc"]),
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
target, toolchain, version, extra = TARGETS[key]
if "MESHKEEP_RUST_TOOLCHAIN" in os.environ:
    toolchain = os.environ["MESHKEEP_RUST_TOOLCHAIN"]
else:
    try:
        reported = subprocess.run(["rustc", "+" + toolchain, "-V"], capture_output=True,
                                  text=True, check=True).stdout.split()
    except (OSError, subprocess.CalledProcessError):
        fail("rustup toolchain %s is not installed (rustc %s)" % (toolchain, version))
    # The Espressif fork reports e.g. "1.93.0-nightly".
    if len(reported) < 2 or reported[1].split("-")[0] != version:
        fail("toolchain %s is rustc %s, want %s" % (toolchain, " ".join(reported[1:2]), version))

def core_git(*args):
    try:
        return subprocess.run(["git", "-C", core, *args], capture_output=True,
                              text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ""


def is_git_hash(s):
    return 7 <= len(s) <= 40 and all(c in "0123456789abcdefABCDEF" for c in s)


# Pass the core version and commit explicitly. Without tags the describe output
# is a bare hash, which the core now reports as 0.0.0; pass the full hash then.
# CI fetches the submodule tags and sets both variables before the build.
core_commit = os.environ.get("MESHKEEP_CORE_COMMIT") or core_git("rev-parse", "--short=12", "HEAD")
core_version = os.environ.get("MESHKEEP_CORE_VERSION")
if not core_version:
    core_version = core_git("describe", "--tags", "--always", "--abbrev=12")
    if not core_version or is_git_hash(core_version):
        core_version = core_git("rev-parse", "HEAD") or core_version
print("meshkeep: core %s (%s)" % (core_version, core_commit))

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
if core_version:
    child_env["MESHKEEP_CORE_VERSION"] = core_version
if core_commit:
    child_env["MESHKEEP_CORE_COMMIT"] = core_commit
if subprocess.call(cmd, env=child_env) != 0:
    fail("cargo build of meshkeep-ffi failed")

lib_dir = os.path.join(target_dir, target, "firmware")
lib = os.path.join(lib_dir, "libmeshkeep_ffi.a")
env.Append(LIBPATH=[lib_dir], LIBS=["meshkeep_ffi"])  # noqa: F821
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


if env.GetProjectOption("custom_meshkeep_probe", "no") == "yes":  # noqa: F821
    env.Append(LINKFLAGS=["-Wl,--wrap=" + SETUP[key]])  # noqa: F821
    env.AddPostAction(elf, check_linked)  # noqa: F821

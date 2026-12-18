#!/usr/bin/env python3
"""Checks a depot image's loop stack: check_stack.py ENV_BUILD_DIR nrf52|esp32s3.

The ELF must carry the depot's loop stack (meshkeep/depot/stack.cpp): on
ESP32 a strong getArduinoLoopTaskStackSize, on nRF52 __wrap_xTaskCreate.
Then the core's deepest stack on the CONFIGURE path (mk_proto_rx) and at
start (mk_init), from meshkeep/core/tools/stack-report.py, must leave
MARGIN bytes of the loop stack for the C++ frames above it and headroom.

meshkeep-spec#296. Run after `pio run -e <depot env>`.
"""
import glob
import os
import re
import subprocess
import sys

# Bytes of the loop stack kept for loop(), the web and serial frames that
# lead to the core (about 1 KB measured on the Heltec V3), and headroom.
MARGIN = 4096

TOOLS = {
    "esp32s3": ("xtensa", "toolchain-xtensa-esp32s3/bin/xtensa-esp32s3-elf-", "xtensa-esp32s3-none-elf"),
    "nrf52": ("thumb", "toolchain-gccarmnoneeabi/bin/arm-none-eabi-", "thumbv7em-none-eabihf"),
}

here = os.path.dirname(os.path.abspath(__file__))
root = os.path.dirname(os.path.dirname(here))
build, platform = sys.argv[1], sys.argv[2]
arch, prefix, target = TOOLS[platform]
pkgs = os.path.expanduser("~/.platformio/packages/")
elf = os.path.join(build, "firmware.elf")
# meshkeep/build/rust.py: one Rust target dir for every env, beside the env dirs.
lib = os.path.join(os.path.dirname(os.path.abspath(build)), "meshkeep-rust", target, "firmware", "libmeshkeep_ffi.a")


def define(name):
    text = open(os.path.join(root, "meshkeep", "depot", "stack.h")).read()
    want = "defined(ESP32)" if platform == "esp32s3" else "#else"
    block = text.split(want, 1)[1]
    m = re.search(r"#define %s \((\d+) \* 1024\)" % name, block)
    return int(m.group(1)) * 1024


nm = subprocess.run([pkgs + prefix + "nm", elf], capture_output=True, text=True, check=True).stdout
syms = {line.split()[-1]: line.split()[-2] for line in nm.splitlines() if len(line.split()) >= 2}
if platform == "esp32s3":
    ok = syms.get("_Z27getArduinoLoopTaskStackSizev") == "T"
    print("getArduinoLoopTaskStackSize: %s" % syms.get("_Z27getArduinoLoopTaskStackSizev", "absent"))
else:
    ok = "__wrap_xTaskCreate" in syms
    print("__wrap_xTaskCreate: %s" % ("present" if ok else "absent"))
if not ok:
    sys.exit("check_stack: the depot loop stack is not linked")

stack = define("MK_LOOP_STACK_BYTES")
budget = stack - MARGIN
if arch == "thumb":
    sysroot = subprocess.run(["rustc", "+1.93.1", "--print", "sysroot"], capture_output=True, text=True,
                             check=True).stdout.strip()
    objdump = glob.glob(os.path.join(sysroot, "lib", "rustlib", "*", "bin", "llvm-objdump"))[0]
else:
    objdump = pkgs + prefix + "objdump"
print("loop stack %d bytes, core budget %d (margin %d)" % (stack, budget, MARGIN), flush=True)
sys.exit(subprocess.call([sys.executable, os.path.join(root, "meshkeep", "core", "tools", "stack-report.py"),
                          "--arch", arch, "--objdump", objdump, "--top", "5",
                          "--check", "mk_proto_rx:%d" % budget, "--check", "mk_init:%d" % budget, lib]))

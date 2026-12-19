#!/usr/bin/env python3
"""Checks a depot or probe image's loop stack: check_stack.py ENV_BUILD_DIR nrf52|esp32s3.

The ELF must carry the shared loop stack (meshkeep/common/stack.cpp): on
ESP32 a strong getArduinoLoopTaskStackSize, on nRF52 __wrap_xTaskCreate.
Then the core's deepest stack on the image's entry points, from
meshkeep/core/tools/stack-report.py, must leave MARGIN bytes of the loop
stack for the C++ frames above it and headroom.

Probe images check the member entry points mk_configure, mk_start, mk_rx
and mk_init on the full graph. Depot images check mk_proto_rx and mk_init on
the depot-only graph passed to stack-report.py as --depot-only (member,
outbox and sync removed, as on a depot image), plus the depot receive path
through mk_rx on the same depot-only graph. Companion images have the member
role and use the full graph, checking the entry points the companion
firmware calls (mk_init, mk_restore, mk_start, mk_configure, mk_command,
mk_rx, mk_tick, mk_poll_output, mk_poll_tx, mk_proto_rx, mk_proto_poll and
mk_clock_take).

meshkeep-spec#296. Run after `pio run -e <depot, probe or companion env>`.
"""
import glob
import importlib.util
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
env_dir = os.path.basename(os.path.abspath(build))
is_probe = env_dir.startswith("mk_probe_")
is_depot = env_dir.startswith("mk_depot_")
is_companion = env_dir.startswith("mk_companion_")
if not (is_probe or is_depot or is_companion):
    sys.exit("check_stack: %s is not a mk_probe_, mk_depot_ or mk_companion_ env" % env_dir)


def define(name):
    text = open(os.path.join(root, "meshkeep", "common", "stack.h")).read()
    if "#if defined(MESHKEEP_PROBE)" in text:
        after = text.split("#if defined(MESHKEEP_PROBE)", 1)[1]
        if is_probe or is_companion:
            block = after.split("#else", 1)[0]
        else:
            block = after.split("#else", 1)[1]
        text = block
    m = re.search(r"#define %s \((\d+) \* 1024\)" % name, text)
    if not m:
        sys.exit("check_stack: %s not found in stack.h" % name)
    return int(m.group(1)) * 1024


def check_linked(syms):
    if platform == "esp32s3":
        ok = syms.get("_Z27getArduinoLoopTaskStackSizev") == "T"
        print("getArduinoLoopTaskStackSize: %s" % syms.get("_Z27getArduinoLoopTaskStackSizev", "absent"))
    else:
        ok = "__wrap_xTaskCreate" in syms
        print("__wrap_xTaskCreate: %s" % ("present" if ok else "absent"))
    if not ok:
        sys.exit("check_stack: the loop stack is not linked")


def check_depot_rx(path, budget):
    """The depot receive path on the depot-only call graph."""
    spec = importlib.util.spec_from_file_location("stack_report", path)
    sr = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(sr)
    text = subprocess.run([objdump, "-dr", "--no-show-raw-insn", lib], capture_output=True,
                          text=True, check=True).stdout
    frames, calls, _ = (sr.thumb if arch == "thumb" else sr.xtensa)(text.splitlines())
    names = sr.demangle(sorted(frames))

    def depot_only(fn):
        name = sr.short(names.get(fn, fn))
        return not any(m in name for m in ("meshkeep_core::member", "meshkeep_core::outbox", "meshkeep_core::sync"))

    frames = {f: v for f, v in frames.items() if depot_only(f)}
    calls = {f: {c for c in cs if c in frames} for f, cs in calls.items()}
    found = [f for f in frames if sr.bare(names.get(f, f)).endswith(sr.bare("mk_rx"))]
    if len(found) != 1:
        sys.exit("check_stack: --check mk_rx matches %d functions" % len(found))
    total, code_path = sr.worst(found[0], frames, calls, {}, set())
    sr.show("Path from mk_rx (depot graph)", total, code_path, frames, names)
    if total > budget:
        print("Over budget: mk_rx (depot) %d > %d" % (total, budget))
        return 1
    return 0


nm = subprocess.run([pkgs + prefix + "nm", elf], capture_output=True, text=True, check=True).stdout
syms = {line.split()[-1]: line.split()[-2] for line in nm.splitlines() if len(line.split()) >= 2}
if is_probe and "mk_probe_run" not in syms:
    sys.exit("check_stack: probe image has no mk_probe_run")
if is_companion and "mk_init" not in syms:
    sys.exit("check_stack: companion image has no mk_init (core not linked)")
check_linked(syms)

stack = define("MK_LOOP_STACK_BYTES")
budget = stack - MARGIN
if arch == "thumb":
    sysroot = subprocess.run(["rustc", "+1.93.1", "--print", "sysroot"], capture_output=True, text=True,
                             check=True).stdout.strip()
    objdump = glob.glob(os.path.join(sysroot, "lib", "rustlib", "*", "bin", "llvm-objdump"))[0]
else:
    objdump = pkgs + prefix + "objdump"
print("loop stack %d bytes, core budget %d (margin %d)" % (stack, budget, MARGIN), flush=True)
if is_depot:
    checks = ["mk_proto_rx", "mk_init"]
elif is_companion:
    checks = [
        "mk_init", "mk_restore", "mk_start", "mk_configure", "mk_command", "mk_rx", "mk_tick",
        "mk_poll_output", "mk_poll_tx", "mk_proto_rx", "mk_proto_poll", "mk_clock_take",
    ]
else:
    checks = ["mk_configure", "mk_start", "mk_rx", "mk_init"]
cmd = [sys.executable, os.path.join(root, "meshkeep", "core", "tools", "stack-report.py"),
       "--arch", arch, "--objdump", objdump, "--top", "5"]
# Depot images have no member role (max_member_channels 0): use the
# depot-only graph so the core's member paths are not charged to them.
if is_depot:
    cmd.append("--depot-only")
for name in checks:
    cmd += ["--check", "%s:%d" % (name, budget)]
cmd.append(lib)
rc = subprocess.call(cmd)
rc_depot = 0
if is_depot:
    rc_depot = check_depot_rx(os.path.join(root, "meshkeep", "core", "tools", "stack-report.py"), budget)
sys.exit(rc or rc_depot)

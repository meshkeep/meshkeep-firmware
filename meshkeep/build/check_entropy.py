#!/usr/bin/env python3
"""Check the ESP32 entropy glue: every bootloader_random_disable is followed
by the battery ADC restore, and the probe enables the source before mk_probe_run."""
import pathlib
import sys

root = pathlib.Path(__file__).resolve().parents[2]
files = [
    root / "meshkeep/src/boot.cpp",
    root / "meshkeep/common/platform.cpp",
    root / "meshkeep/wifi/manager.cpp",
]
ok = True
for path in files:
    lines = path.read_text().splitlines()
    for i, line in enumerate(lines):
        if "bootloader_random_disable();" not in line:
            continue
        nxt = next((l.strip() for l in lines[i + 1:] if l.strip()), "")
        if nxt != "mk_restore_battery_adc();":
            sys.stderr.write("%s:%d: bootloader_random_disable() not followed by mk_restore_battery_adc()\n" % (path.relative_to(root), i + 1))
            ok = False

boot = (root / "meshkeep/src/boot.cpp").read_text()
if "entropy_hold();\n#endif\n  mk_probe_run" not in boot or "mk_probe_run(&p, MESHKEEP_PROBE_DEPOT, (uint64_t)millis(), print_line);\n#if defined(ESP32)\n  entropy_release();" not in boot:
    sys.stderr.write("meshkeep/src/boot.cpp: mk_probe_run is not bracketed by entropy_hold/entropy_release\n")
    ok = False

depot = (root / "meshkeep/depot/depot.cpp").read_text()
begin = depot.find("void mk_depot_begin")
start = depot.find("start_core(own_prefix)", begin)
if begin < 0 or start < 0 or "mk_platform_entropy_begin();" not in depot[begin:start]:
    sys.stderr.write("meshkeep/depot/depot.cpp: entropy is not enabled before start_core/mk_init\n")
    ok = False

platform = (root / "meshkeep/common/platform.cpp").read_text()
if "void mk_platform_entropy_begin() {\n#if defined(ESP32)" not in platform or "void mk_platform_entropy_end() {\n#if defined(ESP32)" not in platform:
    sys.stderr.write("meshkeep/common/platform.cpp: missing platform entropy begin/end\n")
    ok = False

header = (root / "meshkeep/common/entropy.h").read_text()
if "adcAttachPin(PIN_VBAT_READ);" not in header:
    sys.stderr.write("meshkeep/common/entropy.h: battery ADC restore does not call adcAttachPin(PIN_VBAT_READ)\n")
    ok = False

if not ok:
    sys.exit(1)
print("entropy tests passed")

#!/usr/bin/env python3
"""Checks a depot ELF's radio defaults: check_radio.py ELF bench|plain.

Frequencies are float constants, not strings. A bench image has the whole
bench banner and no 869.618 float. A plain depot image has the 869.618 float
and the radio default banner built from the LORA_* flags, so it carries CR 4/8.
"""
import struct
import sys

elf, mode = sys.argv[1], sys.argv[2]
data = open(elf, "rb").read()
uk = data.count(struct.pack("<f", 869.618))
bench = struct.pack("<f", 869.462)
banner = b"meshkeep: bench radio 869.462 MHz, bw 62.5, sf 8, cr 4/8, tx -9 dBm, repeat off, no adverts"
plain_banner = b"meshkeep: radio default 869.618 MHz, bw 62.5, sf 8, cr 4/8"
ok = True
if mode == "bench":
    ok = uk == 0 and banner in data and data.count(bench) >= 1
else:
    ok = uk >= 1 and banner not in data and plain_banner in data
print(f"{elf}: mode {mode}, 869.618 floats {uk}, bench banner {banner in data}, plain banner {plain_banner in data}, 869.462 floats {data.count(bench)}")
sys.exit(0 if ok else 1)

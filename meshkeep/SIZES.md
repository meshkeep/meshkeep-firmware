# Sizes

What the Meshkeep core adds to each board's image, from the `core` job of the `meshkeep` workflow (meshkeep-spec#69). Each row builds an upstream env and the same env with the core linked (`mk_probe_` env in `meshkeep/platformio.ini`), and compares PlatformIO's size check. The workflow's `sizes` job prints the current table; the figures below are from run 49890947770 on meshkeep-core a611466 (ABI 0.3, `meshkeep-ffi` without RaptorQ), Rust 1.93.1 for nRF52 and Espressif's 1.93.0.0 for ESP32-S3.

- Flash is the app region: the app partition on ESP32 (1.25 MB upstream `default.csv`, 2.94 MB Meshkeep `meshkeep/partitions/4mb.csv` on the T3-S3, 3.19 MB on the 8 MB Heltec V3), the application area on nRF52.
- RAM is static `.data` and `.bss` only. The core's node lives on the heap within `heap_budget`: on a 64-bit host (ABI 0.2) the probe's member holds 1.6 KB and its depot 5.1 KB (peak). On-target heap figures need a bench run of the probe, which prints them on serial.
- "Added" includes the boot probe: about 1 KB of its 3.3 KB static RAM is the probe's record buffer.

| Env | Base | Flash base KB | Flash added KB | Flash free after KB (of KB) | RAM base KB | RAM added KB | RAM free after KB (of KB) |
|---|---|---|---|---|---|---|---|
| mk_probe_RAK_4631_companion_radio_ble | RAK_4631_companion_radio_ble | 499.6 | 166.8 | 29.6 (696.0) | 146.7 | 3.3 | 80.0 (230.0) |
| mk_probe_RAK_4631_repeater | RAK_4631_repeater | 466.4 | 166.8 | 162.8 (796.0) | 37.1 | 3.3 | 189.6 (230.0) |
| mk_probe_t1000e_companion_radio_ble | t1000e_companion_radio_ble | 330.9 | 163.7 | 197.4 (692.0) | 142.4 | 3.3 | 84.2 (230.0) |
| mk_probe_t1000e_repeater | t1000e_repeater | 302.9 | 163.7 | 325.4 (792.0) | 32.6 | 3.3 | 194.1 (230.0) |
| mk_probe_Heltec_v3_companion_radio_ble | Heltec_v3_companion_radio_ble | 1640.3 | 198.0 | 1425.7 (3264.0) | 190.5 | 3.3 | 126.2 (320.0) |
| mk_probe_Heltec_v3_companion_radio_wifi | Heltec_v3_companion_radio_wifi | 1089.6 | 199.1 | 1975.4 (3264.0) | 168.6 | 3.3 | 148.1 (320.0) |
| mk_probe_Heltec_v3_repeater | Heltec_v3_repeater | 1159.4 | 199.0 | 1905.6 (3264.0) | 61.6 | 3.3 | 255.1 (320.0) |
| mk_probe_LilyGo_T3S3_sx1262_companion_radio_ble | LilyGo_T3S3_sx1262_companion_radio_ble | 1192.0 | 198.4 | 1617.6 (3008.0) | 166.1 | 3.3 | 150.6 (320.0) |
| mk_probe_LilyGo_T3S3_sx1262_companion_radio_wifi | mk_base_LilyGo_T3S3_sx1262_companion_radio_wifi | 1019.7 | 198.8 | 1789.5 (3008.0) | 166.5 | 3.3 | 150.2 (320.0) |
| mk_probe_LilyGo_T3S3_sx1262_repeater | LilyGo_T3S3_sx1262_repeater | 1091.2 | 199.1 | 1717.7 (3008.0) | 59.4 | 3.3 | 257.3 (320.0) |

`mk_base_LilyGo_T3S3_sx1262_companion_radio_wifi` is upstream code only: the T3-S3 companion with the WiFi interface, built as upstream's `Heltec_v3_companion_radio_wifi` is, on the 4 MB table. Upstream has no such env. Upstream's WiFi companions replace BLE rather than add to it, which is why they are smaller than the BLE ones.

## What fits

- **ESP32-S3.** The core adds about 199 KB. The T3-S3 does not fit upstream's `default.csv`: its BLE companion is 1192 KB of a 1280 KB slot, and 1390 KB with the core. On the Meshkeep 4 MB table (one 2.94 MB slot) the WiFi companion with the core is 1219 KB. Adding the web page budget (256 KB) and RaptorQ (about 164 KB on ESP32-S3 in the meshkeep-spec#34 spike, which includes HAL code) gives about 1.6 MB, leaving about 1.3 MB of the slot. **The LilyGo T3-S3 fits**, on the 4 MB table only.
- **nRF52840, repeater bases.** Both fit with room: 163 KB (RAK4631) and 325 KB (T1000-E) of flash free after the core.
- **nRF52840, RAK4631 companion.** Fits with 29.6 KB of flash free: little room for anything else. RaptorQ (about 140 KB of flash on thumbv7em in the #34 spike) does not fit; it is short by about 110 KB. This matches the design, which leaves RaptorQ off the nRF52840 in version 1. Options if it is wanted later: drop RaptorQ's 64 KB GF(256) multiply table for a log/exp table pair (smaller, slower), move it to a depot-only build, or trim the upstream companion (the RAK env carries sensor and GPS code the T1000-E's does not).
- **nRF52840, T1000-E companion.** 197 KB of flash free after the core, so RaptorQ's flash would fit; its RAM would not be settled until the bench measures free heap with BLE active (K = 4 decode peaks at about 40 KB on a 32-bit host).

## Not covered here

- RaptorQ is not linked: `meshkeep-ffi` has no `raptorq` feature yet, and the design keeps it off firmware until ADR 0019's conditions are met. The RaptorQ figures above are from the #34 spike, not this build.
- When these measurements ran no image had been run on a board. Bench runs and measured heap and stack figures are in meshkeep-spec `docs/bench-results`.
- A depot's RAM log must be at least five 4 KB segments (core `MIN_SEGMENT_BYTES` and reserve), and the core clamps it to a quarter of `heap_budget`, so a depot needs a budget of at least 80 KB even though the probe's depot holds about 5 KB.

## Depot boards

The T1000-E has no depot build for now: its flash chip's IO3 shares a pin with the LR1110's interrupt line, which can hold the chip in HOLD or RESET while the radio runs. It needs a check on hardware with the radio up (meshkeep-spec#71, [depot/README.md](depot/README.md#pins)). Its `mk_probe_` rows above measure the core only.

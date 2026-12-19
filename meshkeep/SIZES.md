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

## Companion storage

D9 puts the records and event journal under `/mk` on the board's filesystem, with a 96-entry record table and a journal of 64 KB on ESP32-S3, 32 KB with QSPI flash and 16 KB on ExtraFS boards. Upstream's worst case on the same filesystem is 350 contacts (152 bytes each, 53,200), 40 channels (68 bytes each, 2,720) and 100 cached adverts (180 bytes each, 18,000 on nRF52; ESP32 keeps one SPIFFS file each, counted at the same 180 bytes), 73,920 bytes in all. At first boot upstream has not yet filled that worst case: on nRF52 it preallocates only `/adv_blobs` (18,000 bytes), so ExtraFS starts with 82.4 KB free. The record table worst case is 96 files of 1024 + 31 bytes each (101,280 bytes); one more slot of 1055 bytes exists briefly while a record is written. Journal sizes are the D9 totals for the two files.

| Board | Filesystem used | Filesystem size | Upstream worst case | Free bytes upstream leaves | Record table (96 entries) | Journal (D9) | What is left |
|---|---|---|---|---|---|---|---|
| Heltec V3 | SPIFFS (8 MB table, 0xF0000) | 960.0 KiB (983,040 B) | 72.2 KiB (73,920 B) | 887.8 KiB (909,120 B) | 98.9 KiB (101,280 B) | 64.0 KiB (65,536 B) | 724.9 KiB (742,304 B) |
| LilyGo T3-S3 | SPIFFS (4 MB table, 0xF0000) | 960.0 KiB (983,040 B) | 72.2 KiB (73,920 B) | 887.8 KiB (909,120 B) | 98.9 KiB (101,280 B) | 64.0 KiB (65,536 B) | 724.9 KiB (742,304 B) |
| Wio Tracker L1 | QSPI LittleFS (2 MB chip) | 2,048.0 KiB (2,097,152 B) | 72.2 KiB (73,920 B) | 1,975.8 KiB (2,023,232 B) | 98.9 KiB (101,280 B) | 32.0 KiB (32,768 B) | 1,844.9 KiB (1,889,184 B) |
| RAK4631 | ExtraFS (0xD4000, 0x19000) | 100.0 KiB (102,400 B) | 72.2 KiB (73,920 B) | 27.8 KiB (28,480 B) | 98.9 KiB (101,280 B) | 16.0 KiB (16,384 B) | -87.1 KiB (-89,184 B) |
| T1000-E | ExtraFS (0xD4000, 0x19000) | 100.0 KiB (102,400 B) | 72.2 KiB (73,920 B) | 27.8 KiB (28,480 B) | 98.9 KiB (101,280 B) | 16.0 KiB (16,384 B) | -87.1 KiB (-89,184 B) |

Raw sizes: filesystem metadata (SPIFFS pages, LittleFS blocks and directory entries) and the small prefs and identity files on SPIFFS are not counted, so usable free space is a little lower. The ExtraFS rows are provisional until such a board can be tested (D9): with both channels' records at their maximum and upstream's contacts and channels full they do not fit, and even at first boot the worst-case record table and journal leave -32.5 KiB. Running with the firmware's free-space check still works because it only requires the journal's space, not the record table's worst case.

## What fits

- **ESP32-S3.** The core adds about 199 KB. The T3-S3 does not fit upstream's `default.csv`: its BLE companion is 1192 KB of a 1280 KB slot, and 1390 KB with the core. On the Meshkeep 4 MB table (one 2.94 MB slot) the WiFi companion with the core is 1219 KB. Adding the web page budget (256 KB) and RaptorQ (about 164 KB on ESP32-S3 in the meshkeep-spec#34 spike, which includes HAL code) gives about 1.6 MB, leaving about 1.3 MB of the slot. **The LilyGo T3-S3 fits**, on the 4 MB table only.
- **nRF52840, repeater bases.** Both fit with room: 163 KB (RAK4631) and 325 KB (T1000-E) of flash free after the core.
- **nRF52840, RAK4631 companion.** Fits with 29.6 KB of flash free: little room for anything else. RaptorQ (about 140 KB of flash on thumbv7em in the #34 spike) does not fit; it is short by about 110 KB. This matches the design, which leaves RaptorQ off the nRF52840 in version 1. Options if it is wanted later: drop RaptorQ's 64 KB GF(256) multiply table for a log/exp table pair (smaller, slower), move it to a depot-only build, or trim the upstream companion (the RAK env carries sensor and GPS code the T1000-E's does not).
- **nRF52840, T1000-E companion.** 197 KB of flash free after the core, so RaptorQ's flash would fit; its RAM would not be settled until the bench measures free heap with BLE active (K = 4 decode peaks at about 40 KB on a 32-bit host).
- **nRF52840, RAK4631 companion (S17).** The companion image does not fit the 696.0 KB application region on ExtraFS: the link overflows it by 57,152 bytes (55.8 KB; 751.8 KB needed). `mk_companion_RAK_4631_ble` is defined in `meshkeep/platformio.ini` but left out of the CI matrix rather than trimming anything.

## Not covered here

- RaptorQ is not linked: `meshkeep-ffi` has no `raptorq` feature yet, and the design keeps it off firmware until ADR 0019's conditions are met. The RaptorQ figures above are from the #34 spike, not this build.
- When these measurements ran no image had been run on a board. Bench runs and measured heap and stack figures are in meshkeep-spec `docs/bench-results`.
- A depot's RAM log must be at least five 4 KB segments (core `MIN_SEGMENT_BYTES` and reserve), and the core clamps it to a quarter of `heap_budget`, so a depot needs a budget of at least 80 KB even though the probe's depot holds about 5 KB.

## Depot boards

The T1000-E has no depot build for now: its flash chip's IO3 shares a pin with the LR1110's interrupt line, which can hold the chip in HOLD or RESET while the radio runs. It needs a check on hardware with the radio up (meshkeep-spec#71, [depot/README.md](depot/README.md#pins)). Its `mk_probe_` rows above measure the core only.

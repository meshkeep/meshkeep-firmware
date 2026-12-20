# Sizes

What the Meshkeep core adds to each board's image, from the `core` job of the `meshkeep` workflow (meshkeep-spec#69). Each probe row builds an upstream env and the same env with the core and boot probe linked (`mk_probe_` env in `meshkeep/platformio.ini`); each companion row builds an upstream companion env and the same env with the companion role linked (`mk_companion_` env). PlatformIO's size check gives the figures. The workflow's `sizes` job prints the current table; the figures below are from run 50462392890 on meshkeep-core 4edd84b1 (fieldtest-core-v11, ABI 0.9, `meshkeep-ffi` without RaptorQ), Rust 1.93.1 for nRF52 and Espressif's 1.93.0.0 for ESP32-S3.

- Flash is the app region: the app partition on ESP32 (1.25 MB upstream `default.csv`, 2.94 MB Meshkeep `meshkeep/partitions/4mb.csv` on the T3-S3 probe and depot, 2.88 MB `companion-4mb.csv` on the T3-S3 companion, 3.19 MB on the 8 MB Heltec V3; the companion tables take the 64 KB `mkjournal` partition from the end of the app slot, or of the second OTA slot on the Heltec), the application area on nRF52.
- RAM is static `.data` and `.bss` only. The core's node lives on the heap within `heap_budget`: on a 64-bit host (ABI 0.2) the probe's member holds 1.6 KB and its depot 5.1 KB (peak). On-target heap figures need a bench run of the probe, which prints them on serial.
- "Added" for a probe row includes the boot probe: about 1 KB of its 3.3 KB static RAM is the probe's record buffer. Companion rows link the full companion role, including the panic guard and the event journal.

| Env | Base | Flash base KB | Flash added KB | Flash free after KB (of KB) | RAM base KB | RAM added KB | RAM free after KB (of KB) |
|---|---|---|---|---|---|---|---|
| mk_probe_Heltec_v3_companion_radio_ble | Heltec_v3_companion_radio_ble | 1640.3 | 237.2 | 1386.5 (3264.0) | 190.5 | 2.0 | 127.4 (320.0) |
| mk_probe_Heltec_v3_companion_radio_wifi | Heltec_v3_companion_radio_wifi | 1089.6 | 238.1 | 1936.4 (3264.0) | 168.6 | 2.0 | 149.4 (320.0) |
| mk_probe_Heltec_v3_repeater | Heltec_v3_repeater | 1159.4 | 238.0 | 1866.7 (3264.0) | 61.6 | 2.0 | 256.4 (320.0) |
| mk_probe_LilyGo_T3S3_sx1262_companion_radio_ble | LilyGo_T3S3_sx1262_companion_radio_ble | 1192.0 | 237.9 | 1578.1 (3008.0) | 166.1 | 2.0 | 151.9 (320.0) |
| mk_probe_LilyGo_T3S3_sx1262_companion_radio_wifi | mk_base_LilyGo_T3S3_sx1262_companion_radio_wifi | 1019.7 | 238.4 | 1749.8 (3008.0) | 166.5 | 2.0 | 151.5 (320.0) |
| mk_probe_LilyGo_T3S3_sx1262_repeater | LilyGo_T3S3_sx1262_repeater | 1091.2 | 238.4 | 1678.4 (3008.0) | 59.4 | 2.0 | 258.5 (320.0) |
| mk_probe_RAK_4631_companion_radio_ble | RAK_4631_companion_radio_ble | 499.6 | 196.4 | 0.0 (696.0) | 146.7 | 2.0 | 81.3 (230.0) |
| mk_probe_RAK_4631_repeater | RAK_4631_repeater | 466.4 | 196.4 | 133.2 (796.0) | 37.1 | 2.0 | 190.9 (230.0) |
| mk_probe_t1000e_companion_radio_ble | t1000e_companion_radio_ble | 330.9 | 193.2 | 167.8 (692.0) | 142.4 | 2.0 | 85.5 (230.0) |
| mk_probe_t1000e_repeater | t1000e_repeater | 302.9 | 193.3 | 295.8 (792.0) | 32.6 | 2.0 | 195.4 (230.0) |
| mk_companion_Heltec_v3_ble | Heltec_v3_companion_radio_ble | 1640.3 | 305.8 | 1317.9 (3264.0) | 190.5 | 6.5 | 123.0 (320.0) |
| mk_companion_Heltec_v3_usb | Heltec_v3_companion_radio_usb | 650.2 | 319.1 | 2294.7 (3264.0) | 101.2 | 6.3 | 212.4 (320.0) |
| mk_companion_Heltec_v3_usb_bench | Heltec_v3_companion_radio_usb | 650.2 | 319.4 | 2294.4 (3264.0) | 101.2 | 6.3 | 212.4 (320.0) |
| mk_companion_LilyGo_T3S3_sx1262_ble | LilyGo_T3S3_sx1262_companion_radio_ble | 1192.0 | 307.3 | 1508.7 (3008.0) | 166.1 | 6.3 | 147.6 (320.0) |
| mk_companion_WioTrackerL1_ble | WioTrackerL1_companion_radio_ble | 431.2 | 250.8 | 10.0 (692.0) | 145.4 | 6.3 | 78.3 (230.0) |
| mk_companion_WioTrackerL1_usb | WioTrackerL1_companion_radio_usb | 421.7 | 250.8 | 19.5 (692.0) | 141.0 | 6.3 | 82.6 (230.0) |
| mk_companion_WioTrackerL1_usb_bench | WioTrackerL1_companion_radio_usb | 421.7 | 251.1 | 19.2 (692.0) | 141.0 | 6.3 | 82.6 (230.0) |
| mk_companion_t1000e_ble | t1000e_companion_radio_ble | 330.9 | 253.2 | 107.8 (692.0) | 142.4 | 6.3 | 81.2 (230.0) |

`mk_base_LilyGo_T3S3_sx1262_companion_radio_wifi` is upstream code only: the T3-S3 companion with the WiFi interface, built as upstream's `Heltec_v3_companion_radio_wifi` is, on the 4 MB table. Upstream has no such env. Upstream's WiFi companions replace BLE rather than add to it, which is why they are smaller than the BLE ones.

## Companion storage

D9 puts the records under `/mk` on the board's filesystem, with a 96-entry record table. The event journal is 64 KB: on ESP32-S3 in its own `mkjournal` flash partition outside the filesystem, so the ESP32 rows below take nothing from SPIFFS for it; 32 KB in files with QSPI flash and 16 KB on ExtraFS boards. Upstream's worst case on the same filesystem is 350 contacts (152 bytes each, 53,200), 40 channels (68 bytes each, 2,720) and 100 cached adverts (180 bytes each, 18,000 on nRF52; ESP32 keeps one SPIFFS file each, counted at the same 180 bytes), 73,920 bytes in all. At first boot upstream has not yet filled that worst case: on nRF52 it preallocates only `/adv_blobs` (18,000 bytes), so ExtraFS starts with 82.4 KB free. The record table worst case is 96 files of 1024 + 31 bytes each (101,280 bytes); one more slot of 1055 bytes exists briefly while a record is written. Journal sizes are the D9 totals for the two files.

| Board | Filesystem used | Filesystem size | Upstream worst case | Free bytes upstream leaves | Record table (96 entries) | Journal (D9) | What is left |
|---|---|---|---|---|---|---|---|
| Heltec V3 | SPIFFS (default_8MB.csv, 0x670000, 0x180000) | 1,536.0 KiB (1,572,864 B) | 72.2 KiB (73,920 B) | 1,463.8 KiB (1,498,944 B) | 98.9 KiB (101,280 B) | 0 (own partition) | 1,364.9 KiB (1,397,664 B) |
| LilyGo T3-S3 | SPIFFS (4 MB table, 0xF0000) | 960.0 KiB (983,040 B) | 72.2 KiB (73,920 B) | 887.8 KiB (909,120 B) | 98.9 KiB (101,280 B) | 0 (own partition) | 788.9 KiB (807,840 B) |
| Wio Tracker L1 | QSPI LittleFS (2 MB chip) | 2,048.0 KiB (2,097,152 B) | 72.2 KiB (73,920 B) | 1,975.8 KiB (2,023,232 B) | 98.9 KiB (101,280 B) | 32.0 KiB (32,768 B) | 1,844.9 KiB (1,889,184 B) |
| RAK4631 | ExtraFS (0xD4000, 0x19000) | 100.0 KiB (102,400 B) | 72.2 KiB (73,920 B) | 27.8 KiB (28,480 B) | 98.9 KiB (101,280 B) | 16.0 KiB (16,384 B) | -87.1 KiB (-89,184 B) |
| T1000-E | ExtraFS (0xD4000, 0x19000) | 100.0 KiB (102,400 B) | 72.2 KiB (73,920 B) | 27.8 KiB (28,480 B) | 98.9 KiB (101,280 B) | 16.0 KiB (16,384 B) | -87.1 KiB (-89,184 B) |

Raw sizes: filesystem metadata (SPIFFS pages, LittleFS blocks and directory entries) and the small prefs and identity files on SPIFFS are not counted, so usable free space is a little lower. The ExtraFS rows are provisional until such a board can be tested (D9): with both channels' records at their maximum and upstream's contacts and channels full they do not fit, and even at first boot the worst-case record table and journal leave -32.5 KiB. Running with the firmware's free-space check still works because it only requires the journal's space, not the record table's worst case.

## What fits

- **ESP32-S3.** The core adds about 237 KB to a probe image and the companion role about 305 KB. The T3-S3 does not fit upstream's `default.csv`: its BLE companion is 1192 KB of a 1280 KB slot, and 1430 KB with the probe core. On the Meshkeep 4 MB companion table (one 2.88 MB slot) the T3-S3 companion fits with 1508.7 KB free; the Heltec V3 companion has 1317.9 KB free (BLE) and 2294.7 KB (USB). Adding the web page budget (256 KB) and RaptorQ (about 164 KB on ESP32-S3 in the meshkeep-spec#34 spike, which includes HAL code) still leaves about 1 MB of the T3-S3 slot.
- **nRF52840, repeater bases.** Both fit with room: 133 KB (RAK4631) and 296 KB (T1000-E) of flash free after the probe core.
- **nRF52840, RAK4631 companion.** The probe image left 0.0 KB free; with the core's heap limits (meshkeep-spec#343) it needs about 1.5 KB more than the application region holds, so `mk_probe_RAK_4631_companion_radio_ble` is left out of the CI matrix too and its row above is the last that fitted. The companion image does not fit the 696.0 KB application region on ExtraFS: the link overflows it by 57,664 bytes (56.3 KB; 752.3 KB needed). `mk_companion_RAK_4631_ble` is defined in `meshkeep/platformio.ini` but left out of the CI matrix rather than trimming anything. RaptorQ (about 140 KB of flash on thumbv7em in the #34 spike) does not fit either.
- **nRF52840, T1000-E companion.** 107.8 KB of flash free after the companion role, so it fits with room; its RAM would not be settled until the bench measures free heap with BLE active (K = 4 decode peaks at about 40 KB on a 32-bit host).
- **nRF52840, Wio Tracker L1 companion.** The BLE image has 10.0 KB and the USB image 19.5 KB of flash free; it fits but needs watching before any addition.

## Not covered here

- RaptorQ is not linked: `meshkeep-ffi` has no `raptorq` feature yet, and the design keeps it off firmware until ADR 0019's conditions are met. The RaptorQ figures above are from the #34 spike, not this build.
- When these measurements ran no image had been run on a board. Bench runs and measured heap and stack figures are in meshkeep-spec `docs/bench-results`.
- A depot's RAM log must be at least five 4 KB segments (core `MIN_SEGMENT_BYTES` and reserve), and the core clamps it to a quarter of `heap_budget`, so a depot needs a budget of at least 80 KB even though the probe's depot holds about 5 KB.

## Depot boards

The T1000-E has no depot build for now: its flash chip's IO3 shares a pin with the LR1110's interrupt line, which can hold the chip in HOLD or RESET while the radio runs. It needs a check on hardware with the radio up (meshkeep-spec#71, [depot/README.md](depot/README.md#pins)). Its `mk_probe_` rows above measure the core only.

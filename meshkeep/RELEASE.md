# Releasing firmware

Upstream's `RELEASE.md` covers upstream's tags, which are disabled here. Meshkeep releases come from the `meshkeep-release` workflow (`.github/workflows/meshkeep-release.yml`).

## Cutting a release

1. Follow [UPSTREAM.md](UPSTREAM.md) up to the compatibility test, and record the result in `meshkeep/COMPAT.md` with the full 40-character SHA of the commit that was tested. The tag may then be on that commit or on a later one that changes nothing but `meshkeep/COMPAT.md` (so the record can be committed after the test).
2. Write the release notes as the message of an annotated tag on that commit: `git tag -a meshkeep-vX.Y.Z-upstream-A.B.C <full-sha> -F notes.md`, then `git push origin meshkeep-vX.Y.Z-upstream-A.B.C`. A lightweight tag is refused.
3. The workflow builds every image, bundles them and publishes a GitHub release marked pre-release, with the tag message as its notes. Edit the release to drop the pre-release mark once the images are tested on hardware.

The workflow refuses to run past its gate unless the tag is annotated and a SHA in `meshkeep/COMPAT.md` is the tag's commit or an ancestor that differs from it only in `COMPAT.md`, Markdown files or workflow files. Depot and stock images use the depot record; companion images additionally need a `PASS` line in the companion record, matching the tag by the same rule. Manual runs that are not dry runs are refused off a tag.

Any ESP32 companion release also needs [meshkeep-spec#228](https://github.com/meshkeep/meshkeep-spec/issues/228) (ESP32 entropy source on before `mk_init`), because the sender epoch and journal ID come from that source.

## What is built

Every build sets `-DMESHKEEP_RELEASE=1` and labels the firmware `vX.Y.Z-upstream-A.B.C-<commit>`. The `mk_depot_RAK_4631` image is left out until an nRF52 depot has run on hardware. Companion images are built only for the boards named by the owner; the default is the Heltec V3 and the Wio Tracker L1, set in `MESHKEEP_COMPANION_BOARDS` in the workflow.

| Envs | Images |
| --- | --- |
| `RAK_4631_companion_radio_ble`, `t1000e_companion_radio_ble` (nRF52) | `.uf2` (drag onto the bootloader drive) and `.zip` (serial or OTA DFU) |
| `mk_companion_WioTrackerL1_ble`, `mk_companion_WioTrackerL1_usb` (nRF52) | `.uf2` and `.zip` |
| `mk_depot_Heltec_v3`, `mk_depot_heltec_v4`, `mk_depot_LilyGo_T3S3_sx1262`, `mk_companion_Heltec_v3_ble`, `mk_companion_Heltec_v3_usb`, and the Heltec V3, Heltec V4, LilyGo T3S3 and T-Beam S3 Supreme `_companion_radio_ble` (ESP32-S3) | `-merged.bin` (bootloader, partitions and app, flash at offset 0) and `.bin` (app only, for updates), the merged image made by upstream's `merge-bin.py` |

The ESP32 companion images use `meshkeep/partitions/companion-4mb.csv` and `companion-8mb.csv`, which add the `mkjournal` partition. A board must have the `-merged.bin` written at offset 0 once to get the table, without erasing the flash first (`esptool write_flash 0x0`, not the depot guide's erase-flash recipe); an app-only `.bin` update keeps the old table, and the companion then runs as a stock companion until the full image is flashed. Records are kept when the flash is not erased; the event journal starts again and the phone gets `GAP`. The merged image also rewrites `nvs` (cleared) and `otadata` (a fresh boot entry), because it spans offset 0 to the end of the app. Anything kept in `nvs` is lost on a merged flash, with or without an erase, including Bluetooth pairings and Wi-Fi settings.

Probe and blocktest envs are test images and are never released. Stock repeaters and room servers are not shipped.

The release also carries `NOTICE.txt` and the licence texts (upstream MeshCore MIT, Meshkeep core MIT, ESP-IDF Apache-2.0, arduino-esp32 LGPL-2.1; sources in `meshkeep/release/`), `THIRD-PARTY-NOTICES.txt` (full texts for the PlatformIO libraries and framework packages, collected by `meshkeep/build/notices.py` from each package's licence files at build time, plus the core's Rust crates from `cargo about` with `meshkeep/release/about.toml`) and `SHA256SUMS` over every file: `sha256sum -c SHA256SUMS`.

## Dry run

Run the workflow by hand on a branch with `dry_run` left on (the default): `gh workflow run meshkeep-release.yml --ref <branch>`. It skips the tag checks, builds and bundles everything and uploads the `release-bundle-dry-run` artifact instead of creating a release. Packaging is `meshkeep/build/release.sh`.

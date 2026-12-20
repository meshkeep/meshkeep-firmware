# Meshkeep code

All Meshkeep code for this fork lives in this directory. Code outside it is upstream MeshCore, tracked from meshcore-dev `main` on the `upstream` branch.

The design, decisions and wire format are in [meshkeep-spec](https://github.com/meshkeep/meshkeep-spec). The fork's licence is in [../license.txt](../license.txt).

## Building with the core

The Meshkeep core is the `meshkeep-ffi` static library from [meshkeep-core](https://github.com/meshkeep/meshkeep-core), pinned as the submodule `meshkeep/core`. The Meshkeep envs are in `meshkeep/platformio.ini`, which upstream's `platformio.ini` does not read. From the repository root:

```
git submodule update --init meshkeep/core
pio run -c meshkeep/platformio.ini -e mk_probe_RAK_4631_companion_radio_ble
```

`meshkeep/build/rust.py` builds the library with cargo for the env's target and links it. nRF52 needs rustup's `1.93.1` toolchain with the `thumbv7em-none-eabihf` target. ESP32-S3 needs Espressif's Rust toolchain, installed by [espup](https://github.com/esp-rs/espup) as `esp` (`espup install --targets esp32s3 --toolchain-version 1.93.0.0`); `MESHKEEP_RUST_TOOLCHAIN` names another.

Each `mk_probe_` env is an upstream env plus the core and a boot probe (`meshkeep/src`): after upstream's `setup()` it creates the node, joins a test channel (companions) or provisions a test depot channel (repeaters), and prints the ABI version, status and heap use on serial. The envs link with `-Wl,--wrap` on `setup`, so no upstream file changes; the build fails if the probe or the core is missing from the image. Probe images are test images: the test channel's secret is public. Release builds pass `-D MESHKEEP_RELEASE=1`, which the probe refuses, and the workflow builds no probe image on tag runs. `rust.py` checks that the toolchain's rustc reports the pinned version. Sizes are in [SIZES.md](SIZES.md).

## Randomness

The core's `random` hook must return cryptographic-quality bytes from its first call: node and depot keys, sender epochs, nonces and journal IDs come from it.

- ESP32: `esp_fill_random`, which is true random only while WiFi or Bluetooth is running or the bootloader entropy source is on. The probe turns the bootloader source on before `mk_init`; every core draw on all envs brackets it with `bootloader_random_enable()` and `bootloader_random_disable()` when neither radio is running. After each disable the battery-sense ADC pin is reattached, because the source uses the SAR ADC that battery sense reads and IDF requires the source off before ADC use. A depot's WiFi access point is an RF entropy source while it runs.
- nRF52: the SoftDevice's RNG (`sd_rand_application_vector_get`) while the SoftDevice is enabled, otherwise the `NRF_RNG` peripheral with bias correction (`RNG_CONFIG_DERCEN_Msk`).

The probe and the depot share the ADC restore in `meshkeep/common/entropy.h`. A before/after battery reading on the Heltec V3 is still to be taken on the bench.

## Depot

The depot role (`mk_depot_` envs and their `_bench` images), the store block devices, partition tables and the store self-test are in [depot/README.md](depot/README.md).

## Companion

The companion role (`mk_companion_` envs) runs the member outbox and sync on the radio, with records on the board's filesystem, the event journal on its own flash partition on ESP32 (files on nRF52) and the panic loop guard. Envs exist for the Heltec V3, Wio Tracker L1, LilyGo T3-S3 and T1000-E; the RAK4631 companion overflows its 696 KB app region by 57,664 bytes and is not built in CI. The two bench images are `mk_companion_Heltec_v3_usb_bench` and `mk_companion_WioTrackerL1_usb_bench`. Glue, the panic guard and the storage budget are in [companion/README.md](companion/README.md), with sizes in [SIZES.md](SIZES.md). Companion release images are built by the release workflow only for the boards the owner names and only with a passing companion compatibility record in [COMPAT.md](COMPAT.md).

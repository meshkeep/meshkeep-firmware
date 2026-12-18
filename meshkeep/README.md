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

- ESP32: `esp_fill_random`, which is true random only while WiFi or Bluetooth is running or the bootloader entropy source is on. The firmware calls `bootloader_random_enable()` before `mk_init` and brackets each core draw with it when neither radio is on, then `bootloader_random_disable()` after. The bootloader source uses the SAR ADC that battery sense reads, so it cannot stay on for the whole run; on repeater and depot envs, which never start WiFi or Bluetooth, the source is on for every core call and draw.
- nRF52: the SoftDevice's RNG (`sd_rand_application_vector_get`) while the SoftDevice is enabled, otherwise the `NRF_RNG` peripheral with bias correction (`RNG_CONFIG_DERCEN_Msk`).

The boot probe and the depot use the same rule. The depot also leaves the bootloader source off while its WiFi access point is running.

## Depot

The depot role (`mk_depot_` envs and their `_bench` images), the store block devices, partition tables and the store self-test are in [depot/README.md](depot/README.md).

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

## Depot

The depot role (`mk_depot_` envs and their `_bench` images), the store block devices, partition tables and the store self-test are in [depot/README.md](depot/README.md).

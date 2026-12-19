# Depot

Firmware side of the Meshkeep depot: the depot role built on the repeater, and the store's block device for each board.

## Depot role

`mk_depot_<board>` envs in `meshkeep/platformio.ini` build the depot: upstream's repeater (`examples/simple_repeater/MyMesh.cpp`, unchanged) with the core linked and the board's store device. A depot is also the site's repeater; repeating stays under the repeater's own settings.

| Env | Board | Store |
|---|---|---|
| `mk_depot_Heltec_v3` | Heltec V3 | flash `mkstore` |
| `mk_depot_heltec_v4` | Heltec V4 | flash `mkstore` |
| `mk_depot_LilyGo_T3S3_sx1262` | LilyGo T3-S3 | microSD |
| `mk_depot_RAK_4631` | RAK4631 with RAK15001 | QSPI NOR |

The T1000-E has no depot build yet: see [pins](#pins). The T-Beam Supreme has a store adapter and a self-test env but no depot env yet.

```
pio run -c meshkeep/platformio.ini -e mk_depot_RAK_4631
```

- **Radio defaults.** Plain depot images default to the UK/EU Narrow preset (meshkeep-spec#301): 869.618 MHz, 62.5 kHz, SF 8, CR 4/8. `[meshkeep_depot]` in `meshkeep/platformio.ini` sets upstream's `LORA_FREQ`, `LORA_BW`, `LORA_SF` and `LORA_CR` build flags, which seed the repeater's initial prefs and the radio init; no upstream file changes. Upstream's board default is CR 4/5. The preset applies to a fresh install: a board with saved prefs keeps them until they are reset or changed with `set radio`. The boot prints `meshkeep: radio default 869.618 MHz, bw 62.5, sf 8, cr 4/8`; CI (`meshkeep/build/check_radio.py`) checks a plain depot ELF carries that banner and the 869.618 float. The `_bench` envs keep their own settings.
- **`main.cpp`** is a copy of upstream's repeater `main.cpp` with every change marked `Meshkeep:`, kept in step with upstream at each merge ([UPSTREAM.md](../UPSTREAM.md)). The repeater's power saving is forced off (a marked change in `main.cpp`): its sleep would hold up the core's timers. The `powersaving` setting is still accepted and stored, but has no effect in a depot.
- **Receive.** `DepotMesh` overrides `logRxRaw`, which MeshCore calls with every decoded frame, and passes it to `mk_rx`. A stored packet is appended and synced inside that call; events and record writes wait for the loop.
- **Transmit.** When MeshCore's queue has nothing due and no depot packet is waiting, `DepotMesh::feedDepot` takes one packet from `mk_poll_tx`, marks it seen and queues it with no delay at 0xF0 plus its class: statuses and lists, announcements, replays and push batches, push symbols. MeshCore sends the lowest first, and upstream queues nothing above 63 (a forwarded flood's hop count), so everything the repeater sends goes ahead of depot packets. The airtime factor is the repeater's.
- **Time.** `millis()` extended to 64 bits; no wall clock. The core keeps running time in the log itself.
- **Records** are files under `/mk`, two slots per key with a sequence number and CRC, so a power cut mid-write keeps the old copy: SPIFFS on ESP32; on nRF52 a 32 KB LittleFS at 0xE5000, the top of upstream's ExtraFS region, never InternalFS. The nRF52 depot envs link with `meshkeep/boards/*_mkrecords.ld`, which end the app at 0xE5000: upstream's `_extrafs` scripts, which keep 100 KB for ExtraFS, leave the RAK4631 depot 2.5 KB short of flash.
- **Randomness.** ESP32: `esp_fill_random` with the bootloader entropy source on before `mk_init` and around every later draw, then off and the battery ADC pin reattached, since battery sense shares the ADC (meshkeep-spec#228). While the access point is on, the WiFi radio is the entropy source and the bootloader source stays off. nRF52: the SoftDevice's RNG, or the RNG peripheral with bias correction before the SoftDevice is up.
- **No adverts** from the depot role. The repeater's own adverts are unchanged.

### Heap and store size

Each board has a fixed heap budget and a fixed number of store blocks (`MESHKEEP_HEAP_BUDGET`, `MESHKEEP_STORE_BLOCKS`), so the geometry the core sees never changes between boots: a log that shrank past its head would be lost. The core refuses a device whose worst-case RAM index (every segment full of minimum-size records) exceeds half the budget, so the block count is what the budget holds (`mk_blocks_within` in `glue.cpp`, checked by the host test and again at start); the rest of the device is left unused. The depot stays off if the heap cannot spare the budget plus a reserve for MeshCore (`MESHKEEP_HEAP_RESERVE`). On boards with PSRAM the core's allocations go there first.

| Board | Budget | Reserve | Store blocks |
|---|---|---|---|
| Heltec V3 (no PSRAM) | 128 KB | 64 KB | 96 of 768 (384 KB of 3 MB) |
| Heltec V4 (2 MB PSRAM) | 1 MB | 64 KB | 768 (all 3 MB) |
| LilyGo T3-S3 (2 MB PSRAM) | 384 KB | 64 KB | 256 (all 16 MB) |
| RAK4631 | 112 KB | 24 KB | 80 of 512 (320 KB of 2 MB) |

Figures are provisional until the bench measures free heap and the index. A tighter bound in the core would let the Heltec V3 and RAK4631 use more (meshkeep-spec#243). Changing a board's block count later moves its log: reset the depot when flashing such a build.

### Provisioning over USB

The serial port carries both the repeater CLI and Meshkeep frames (wire format section 8): a `<` as the first byte of a line starts a frame, 2-byte little-endian length, then the frame, with no echo. A frame not complete within 1 s is dropped. Meshkeep frames go to the core's sub-protocol server (`mk_proto_rx`); any other frame is answered `RESP_CODE_ERR`, `ERR_CODE_UNSUPPORTED_CMD`. Replies are `>` frames. A CLI line ends the session, as does the link going down: DTR on nRF52, the USB host disconnecting on ESP32-S3 boards with native USB (Heltec V4, T3-S3; the Heltec V3's USB is a UART bridge, so not there). `mkhost` and the app provision a depot this way.

`DEPOT_RESET` writes a reset flag and deletes record classes 4 to 7, answers `OK`, then wipes the whole store device in bulk (partition erase, QSPI chip erase, or every card block header), removes the flag and reboots. A boot that finds the flag finishes the wipe before starting, so a power cut during the erase still completes the reset. If the flag cannot be written, the depot wipes first and answers after; if the wipe fails too, it answers `0x87` (`MK_ERR_STORAGE`) instead of `OK`. A depot that is off (store or core failed) still takes `DEPOT_RESET` over USB, and answers other Meshkeep ops `UNKNOWN_OP`.

### Over WiFi (ESP32)

While the access point is on, `meshkeep/web` serves port 80 (meshkeep-spec#197): the depot page at `/`, `/mk.js` and `/mk.wasm` (gzipped, `ETag` from the image's ELF SHA-256, `Cache-Control: no-cache`, `Connection: close`, `304` on a matching `If-None-Match`) and the `/mk` WebSocket; any other path is 404. Each binary message is one companion frame with no serial header or length, the same frames as on USB: Meshkeep frames go to the core as transport 2 (the radio's own access point; 3 from a station network, which depots never join), other frames are answered `RESP_CODE_ERR`. Text, empty, fragmented and over-176-byte messages are dropped; a message over 1 KB closes the socket. At most 2 WebSockets: the next is closed with 1013. One client address holds at most 4 of the server's 7 sockets, so idle connections from one station cannot lock out the rest; several stations together still can, and all need the AP password. A ping every 30 s; a socket that has not answered for 60 s is closed. Closing a WebSocket ends its session. A depot that is off answers Meshkeep ops `UNKNOWN_OP` here: `DEPOT_RESET` without a password is USB only. `esp_http_server` runs in its own task; frames reach the core from the loop, at most 8 events per pass so a flood cannot starve the radio. Opens and closes wait for queue room, in 10 ms steps, until the server is stopping.

ESP32 depot envs define `DISABLE_WIFI_OTA` and leave out upstream's OTA libraries (ESPAsyncWebServer, AsyncTCP, AsyncElegantOTA), so `start ota` opens no `MeshCore-OTA` access point; CI checks the library list. `meshkeep/web/tools/hello.py` sends `HELLO` over `/mk` and prints the reply, for the bench. The page's sources are `meshkeep/web/assets`: `index.html` with its CSS inline, `qr.js` (the QR encoder, our own code from ISO/IEC 18004, MIT) and `mk.js` (the page). `meshkeep/build/web.py`, a pre-script of every ESP32 depot env, runs `meshkeep/web/tools/assets.py`, which builds `meshkeep-wasm` from `meshkeep/core` (the wasm32 target and the pinned `wasm-bindgen-cli` are needed), joins the glue, `qr.js` and `mk.js` into the served `mk.js`, gzips the three files into `page_gz.h` in the env's build dir, prints their sizes and fails the build over 256 KB in all. `meshkeep/web/test/run.sh` runs the QR encoder's node tests (`qr.test.js`, every version and level decoded by jsQR) and the page's browser tests (Playwright, headless Chromium) against `mkpage-test` from meshkeep-core, a stand-in depot on the core's `proto::Server`.

### CLI

`meshkeep status` prints the store (device, space used, state, running time, heap use against the budget), one line of system heap, and one line per channel: channel hash, depot ID, epoch, packets held, age of the oldest, state. The heap line reads `heap free N, largest N, min N, at start N`: free now, the largest free block, the lowest free figure since boot, and the free heap the start check saw (also on the `depot on` and `depot off` boot lines). On ESP32 these are `heap_caps_get_free_size`, `heap_caps_get_largest_free_block` and `heap_caps_get_minimum_free_size` (8-bit capable, PSRAM included). On nRF52 free and largest are both the gap between the break and `__HeapLimit`, the figure the start check uses (memory freed inside the heap is not counted), and min is the lowest reading taken in the main loop.

The next line reads `loop stack N bytes, N never used`: the loop task's stack and the least of it ever free since boot (`uxTaskGetStackHighWaterMark`). The core runs in the loop task, so this is the figure to read after a CONFIGURE.

### Loop stack

Every core call runs in the loop task, and a depot CONFIGURE and probe member paths go deeper than either platform's default loop stack (meshkeep-spec#296). The shared `meshkeep/common/stack.cpp` sets it to `MK_LOOP_STACK_BYTES` (`stack.h`): 12 KB on depots and 16 KB on `mk_probe_*` images. On ESP32 it uses `SET_LOOP_TASK_STACK_SIZE` (default 8 KB; an overflow trips the canary and reboots). On nRF52 the Adafruit core fixes the loop task at 4 KB with no setting: nRF52 depot and probe envs link with `-Wl,--wrap=xTaskCreate` and the wrapper raises the stack of the task named `loop`. The nRF52 overflow check runs only at task switches and its hook does nothing in a release build, so an overflow there corrupts memory silently. CI (`meshkeep/build/check_stack.py`) checks each depot and probe ELF carries the larger stack and that the core's worst stack on its entry points, from `meshkeep/core/tools/stack-report.py`, leaves the margin it states: depot CONFIGURE and receive paths, and the probe member paths.

## Bench images

`mk_depot_<board>_bench` (all four depot boards) extend the depot envs with `[meshkeep_bench]` in `meshkeep/platformio.ini`. They boot on the bench radio settings from build flags alone: 869.462 MHz, 62.5 kHz, SF 8, CR 4/8, TX power -9 (the SX1262 minimum and the floor upstream's CLI clamps to). On the Heltec V4 the amplifier follows the SX1262 setting. At -9 expect about -3 to +3 dBm conducted (extrapolated from the measurements in meshcore-dev/MeshCore#1708; the V3 gives about -9 dBm), so read V4 bench logs with that in mind, repeat on (relays and traces run, as on a real depot), no boot advert, no periodic adverts, and adverts carry no location (`advert.loc` policy none, as in the stock repeater bench build, so the two compare like with like).

Stored prefs cannot override them. `DepotMesh::begin` (bench builds only, `bench.h`) runs upstream's `begin`, then writes the build's radio, repeat and advert settings over the loaded prefs and applies them to the radio before the loop starts, so a board with old prefs that cannot be erased (nRF52) still boots on the bench settings. The prefs file is not rewritten by the boot (a later `set` saves it, with the bench values). `set radio` and `set freq` only apply after a reboot, which restores the bench values, so they change nothing; the advert interval settings last until the next reboot, and `set repeat` is refused. `get radio`, `get tx` and `get repeat` show the bench values, and the boot prints a line starting `meshkeep: bench radio`. No upstream file changes: `main.cpp` (already a marked copy) prints that line, and `ENABLE_ADVERT_ON_BOOT=0` drops the boot advert.

`tempradio` and `set tx` are refused (`ERR: refused on a bench image`) on serial and over remote admin. What can still change the radio or transmit, all deliberate operator actions: `advert`, `advert.zerohop` and `discover.neighbors` send at once on the bench settings; the stock companion bench build takes `CMD_SET_RADIO_PARAMS` and `CMD_SET_RADIO_TX_POWER` from the app until reboot and `CMD_SEND_SELF_ADVERT` sends on the bench settings; reflashing a non-bench image. The refusal matches the line the way upstream's handler reads it: leading spaces and an `NN|` prefix are skipped first.

Bench images are never released: `bench.h` fails the build with `MESHKEEP_RELEASE`, with the boot advert on, or with a TX power other than -9, and the workflow builds them only on branch runs. CI (`meshkeep/build/check_radio.py`) checks each bench ELF holds the whole boot banner and no 869.618 float constant, and each plain depot ELF holds one. `meshkeep/test/bench_test.cpp` checks the forced settings, built with the flags read from `[meshkeep_bench]`.

### Stock companion

`meshkeep/bench/build-stock-companion.sh [env]` builds meshcore-dev's companion at a2921870 (default env `WioTrackerL1_companion_radio_usb`) from a temporary worktree with the same flags and `meshkeep/bench/stock-companion-bench.patch`, which applies the build's radio settings after stored prefs load (5 assignments in `examples/companion_radio/MyMesh.cpp`, only under `MESHKEEP_BENCH`). The patch is not applied to this repository. The companion sends no advert by itself and has no repeat setting.

## WiFi (ESP32)

`meshkeep/wifi` runs the access point the depot web page and the app's WiFi provisioning use ([web interface, WiFi](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/web-interface.md#wifi)). The rules are in `policy.cpp` and `ap_password.cpp`, host-tested by `meshkeep/test/wifi_test.cpp`; `manager.cpp` is the ESP32 side. The web server and `/mk` WebSocket run while the access point is on: see [over WiFi](#over-wifi-esp32).

- **Access point.** SSID `Meshkeep-XXXX` (last 2 bytes of the AP MAC), WPA2-PSK, `192.168.4.1/24` with DHCP, at most 4 stations, no DNS server, no captive portal. Channel: the depot's ESP-NOW channel setting (ESP-NOW sync is deferred past version 1), else 1; a changed setting restarts the access point 2 s later, after its reply has gone. It starts only if it leaves the board's MeshCore reserve free beside its own 64 KB of internal heap (provisional: WiFi, lwIP, the web server and two WebSockets). The depot's own start check does not count WiFi, so the depot never stays off for it. Depots never join a network.
- **When it is on.** 10 minutes after boot; a short press of GPIO 0 starts the window or restarts it (a longer window set by the CLI is kept); `wifi on [minutes]` (1 to 60, default 10) and `wifi off`. Past the window it stays on while a station is associated or a WebSocket is open, and goes off 2 minutes after the last one goes.
- **Password.** 10 characters from `23456789abcdefghjkmnpqrstuvwxyz`, drawn at first boot with the TRNG and kept in NVS (namespace `mkwifi`). `get wifi.ap.pwd`; `set wifi.ap.pwd <8 to 63 printable>`; `set wifi.ap.pwd` draws a new one. A change restarts the access point.
- **Where commands work.** The serial CLI takes all four. Repeater remote admin over LoRa takes `wifi on` and `wifi off` and refuses the password commands, as do upstream's WiFi TCP server and the WebSocket on companions (`mkw_command` with the link the line came from).
- **Display.** While the access point is on, the screen shows the SSID, password and `http://192.168.4.1` in place of the repeater's, and blanks after 20 s as upstream's does; a short press shows it again. A long press hands the screen back to the repeater (keep holding to power off).
- **Refusal first.** Secret commands over an untrusted link are refused even before the manager starts. During upstream's `region load`, a `wifi` line goes to the WiFi manager, not into the region map, as `meshkeep` lines do.

## Store devices

The core keeps the depot log on a block device ([depot store](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/depot-store.md#platform-interface)), reached through `mk_storage_ops`. `blockdev.h` opens the board's device; one adapter per kind, picked by a build flag in `meshkeep/platformio.ini`.

| Board | Flag | Device | Block | Program unit | Size |
|---|---|---|---|---|---|
| Heltec V3 | `MESHKEEP_STORE_FLASH` | `mkstore` partition, `meshkeep/partitions/8mb.csv` | 4 KB | 4 | 3 MB |
| Heltec V4 | `MESHKEEP_STORE_FLASH` | `mkstore` partition, `meshkeep/partitions/16mb.csv` | 4 KB | 4 | 3 MB |
| RAK4631 with RAK15001 | `MESHKEEP_STORE_QSPI` | the whole external NOR chip over QSPI, sized by its JEDEC ID | 4 KB | 4 | 2 MB |
| LilyGo T3-S3 | `MESHKEEP_STORE_SD` | `MESHKEEP.STO` on the microSD card, 4 MB table `meshkeep/partitions/4mb.csv` | 64 KB | 512 | 16 MB |
| T-Beam Supreme | `MESHKEEP_STORE_SD` | `MESHKEEP.STO` on the microSD card, `meshkeep/partitions/8mb-sd.csv` | 64 KB | 512 | 16 MB |

- **Flash partition.** Read, written and erased through the ESP-IDF partition API. Writes are complete on return, so `sync` does nothing. Never SPIFFS, which upstream uses for its own files.
- **QSPI NOR.** Raw register access to the nRF52840 QSPI peripheral: fast read and page program on one line, 4 KB sector erase, status polled after every write and erase. No LittleFS, no nrfx driver, no interrupt. A JEDEC ID of 00 or FF, or a capacity outside 1 to 16 MB, means no chip and no store.
- **microSD.** The card is mounted FAT; on first use `MESHKEEP.STO` is allocated at 16 MB in one run of clusters, with a marker in its first sector and 0xFF over the first sector of every other block, so nothing left on the card reads as a segment. Each start checks its size, that its clusters are contiguous, and that its first sector reads the same through the file system and through the raw sector driver. After that the store is read and written by sector only. `erase` does nothing and `blank` is always 1. A fragmented or wrong-sized file is refused: delete it, on a freshly formatted card if need be.

### Partition tables

One app slot on every board (OTA is deferred). SPIFFS keeps settings, Meshkeep records and the 64 KB event journal.

| Table | Boards | nvs | app | mkstore | spiffs | coredump |
|---|---|---|---|---|---|---|
| `4mb.csv` | LilyGo T3-S3 | 0x9000, 20 KB | 0x10000, 2.94 MB | none (microSD) | 0x300000, 960 KB | 0x3F0000, 64 KB |
| `8mb.csv` | Heltec V3 | 0x9000, 20 KB | 0x10000, 3.94 MB | 0x400000, 3 MB | 0x700000, 960 KB | 0x7F0000, 64 KB |
| `16mb.csv` | Heltec V4 | 0x9000, 20 KB | 0x10000, 7.94 MB | 0x800000, 3 MB | 0xB00000, 4.94 MB | 0xFF0000, 64 KB |
| `8mb-sd.csv` | T-Beam Supreme | 0x9000, 20 KB | 0x10000, 6.94 MB | none (microSD) | 0x700000, 960 KB | 0x7F0000, 64 KB |

`mkstore` is type `data`, subtype `0x40` (custom), found by its label. Flashing a Meshkeep table over an upstream image moves SPIFFS: the repeater's settings and identity start fresh.

### Pins

- RAK4631: the variant's `PIN_QSPI_*`. The RAK15001's slot may sit on the switched 3V3_S rail (not confirmed from RAK's documents), so the adapter drives WB_IO2 high; a build with `GPS_RAIL_POWER_CONTROL`, which switches that rail off with the GPS, is refused.
- T1000-E: no store build. Its on-board flash (P25Q16H per Seeed's Arduino variant: SCK P0.19, CS P0.20, IO0 to IO2 P0.21 to P0.23, power P1.13) has IO3 on the same pin as the LR1110's DIO1. With the chip's quad-enable bit off, IO3 is HOLD# or RESET#, held low whenever DIO1 idles low, so the store could stop working whenever the radio runs. The QSPI adapter takes `MESHKEEP_QSPI_*` pins for when this is checked on hardware.
- LilyGo T3-S3: SCK 14, MISO 2, MOSI 11, CS 13, from LilyGo's published pin map. Not confirmed in upstream source.
- T-Beam Supreme: SCK 36, MISO 37, MOSI 35, CS 47 (`src/helpers/esp32/TBeamBoard.h`). The board code powers the card's rail. The QMI8658 IMU shares the bus; its CS (GPIO 34) is held high.

The card uses the global `SPI` (FSPI); the radio's `SPIClass` takes HSPI.

## Store self-test

`mk_blocktest_<board>` envs build a test image: a repeater env's board code with the repeater replaced by `meshkeep/blocktest`. It never starts the radio, so it cannot transmit. It writes to the store's last block, so run it before provisioning, or reset the depot afterwards.

```
pio run -c meshkeep/platformio.ini -e mk_blocktest_Heltec_v3 -t upload
pio device monitor -b 115200
```

1. At boot it prints the device and geometry, or why there is none. `info` prints it again.
2. Send `write`. It erases the last block, writes a tagged pattern over the whole block, syncs, and prints the tag.
3. Power-cycle the board (unplug it; a reset button is not enough to test durability).
4. Send `read`. It prints `ok` with the same tag, or the offset of the first wrong byte.
5. Send `wipe` (the `DEPOT_RESET` wipe of the whole device; it prints how long it took), then `read`: on flash it finds no pattern; on a card the pattern's header sector is 0xFF, so it also finds none.

For microSD boards, insert a FAT-formatted card with 16 MB free first; the first boot creates `MESHKEEP.STO`, which takes a few seconds.

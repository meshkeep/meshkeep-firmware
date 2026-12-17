# Depot

Firmware side of the Meshkeep depot: the store's block device for each board (this file), and the depot role built on the repeater.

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

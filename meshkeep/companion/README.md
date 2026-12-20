# Companion

Glue logic for the companion firmware that needs no Arduino or radio, so it runs on the host. Host tests are in `meshkeep/test/companion_test.cpp`, run by `meshkeep/test/run.sh`.

## Tap

`tap.h` and `tap.cpp` implement the per-link tap around one client connection as [companion protocol, session](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/companion-protocol.md#session) requires. Each `mk_tap` carries the link's transport and client ID, whether a session is open, the last connected state, and at most one held outgoing frame.

`mk_tap_route(frame, len, is_meshkeep)` returns `MK_TAP_SWALLOW` for a Meshkeep frame (an accepted `HELLO` opens the link's session), `MK_TAP_PASS` for any other stock frame, or `MK_TAP_PASS_END` for a stock frame whose first byte is `CMD_APP_START` (1) or `CMD_DEVICE_QUERY` (22); that frame passes upstream, the link's session is closed and its held frame is dropped. `mk_tap_connected(now_connected)` records the link's connected state and returns 1 when a drop ends an open session, dropping its held frame. Neither touches another link.

`mk_tap_hold` holds one outgoing frame (bytes and `mk_proto_poll` flags) while the link is connected and nothing is held. `mk_tap_take(busy)` returns the held frame only when the link is connected and not busy, then clears it, so at most one frame goes out per pass. Replies go out whether or not a session is open; the core only produces pushes while a session is open.

## Clock

`clock.h` and `clock.cpp` implement the firmware side of the Meshkeep clock rule in [companion protocol, SET_CLOCK](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/companion-protocol.md#set_clock-0x03) and [core interface, how the fork uses it](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/core-interface.md#how-the-fork-uses-it). `mk_clock_rtc_counts(rtc_now, trusted)` returns 1 when the RTC counts as set: it was set during this boot by the phone (SET_CLOCK or the stock time-set command) or by a GPS fix. A wrapper round the RTC starts watching in `mk_companion_set_rtc`, after MeshCore's `begin()`, so MeshCore's set from the newest contact's time (older or newer than the build) does not count (`mk_clock_sets`, spec #343); a GPS fix writes the board RTC directly and is noted separately on the location provider's waitingTimeSync falling edge (`mk_clock_gps_fix`), never from an RTC jump alone. Any value MeshCore restores or derives at boot stays unknown, whatever its date, and the firmware passes `unix_s` 0 until one of those sources sets it. A trusted set raises a one-shot change flag (`mk_clock_sets_take_change`) and `mk_companion_loop` calls `mk_tick` straight away when it sees it, so waiting messages are re-checked with the new clock instead of at their old timers. `mk_clock_forward(rtc_now, taken)` returns the new RTC value when the time taken from `mk_clock_take` is later than the current RTC, else 0 for no change, so MeshCore's RTC moves forwards only.

## Transmit priority

`meshkeep/depot/glue.cpp` `mk_tx_priority` sends `MK_TX_MEMBER` at priority 1, the priority upstream's `Mesh::sendFlood` gives a companion's own channel message, while depot classes keep 0xF0 plus their class ([core interface, how the fork uses it](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/core-interface.md#how-the-fork-uses-it)).

## Records and journal

Records live under `/mk`: SPIFFS on ESP32, the QSPI flash filesystem on the Wio Tracker L1, and upstream's ExtraFS on the RAK4631 and T1000-E. The record table holds 96 entries (D9: 86 files for two channels).

On ESP32 the event journal is not in SPIFFS. It has its own 64 KB data partition, `mkjournal` (`partitions/companion-4mb.csv`, `companion-8mb.csv`), which the core runs as a ring of sixteen 4 KB erase blocks that survives a reset or power cut at any point ([ADR 0039](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/adr/0039-journal-on-nor-flash.md)). `journal_flash.cpp` gives the core read, program, erase and sync callbacks over `esp_partition` (sync does nothing; program unit 1, or 16 with flash encryption on) through `mk_platform.journal_nor`. If `mk_init` returns -7 (`MK_ERR_STORAGE`, the journal could not be read) the firmware calls `mk_journal_nor_reset` (a new journal over the partition and nothing else, under a reset-pending flag in NVS: set before the first erase, cleared after the new header is synced, and `mk_init` finishes a reset found pending before it reads the journal, so a cut during it never brings the old journal back with a lower next sequence) and then `mk_init` once more (`mk_companion_init_journal`, host-tested): the journal gets a new ID, the phone is answered `GAP`, and channels and the outbox are kept. The panic guard does the same reset when it moves `/mk` aside, since the journal's events describe records that are gone. A board with no `mkjournal` partition runs as a stock companion with `meshkeep: companion off: no mkjournal partition: flash the full image`.

A board upgraded from 0.2.0 has its journal in SPIFFS as `/mk/j0` and `/mk/j1`. The new journal starts empty with a new ID, so the phone gets `GAP` once, and the old files are removed after it has opened. Records stay.

The nRF52 boards keep the journal in files: 32 KB with QSPI flash and 16 KB on ExtraFS. `mk_companion_journal_space_ok` counts the current journal files as available beside the filesystem's free bytes, so a full journal does not switch the core off. Sizes and the per-board storage budget are in [SIZES.md](../SIZES.md).

## Memory

The core builds each member channel with a fixed memory profile: on the ESP32-S3 the radio profile (outbox 32, up to about 85 KB per channel), on the nRF52840 boards the small profile (outbox 4 and smaller tables, at most about 30 KB per channel). Every table is bounded and gives way oldest first; a full outbox refuses a send only when no message is Stored, with a `Refused` event. ESP32 images hold 2 member channels, nRF52840 images 1, since that is what their heap budget holds. `mk_init` refuses a member role whose worst case exceeds the heap budget, and the image then runs as a stock companion with one `meshkeep: companion off` line (meshkeep-spec#343).

## Panic guard

`companion.cpp` keeps the boot counter `/mk/boot` and the counter logic is in `companion.h`, host-tested by `meshkeep/test/companion_test.cpp`. A companion-only `plat.panic` hook increments the counter before rebooting; on boot a reset reason of panic or watchdog (ESP32 `ESP_RST_PANIC`, `ESP_RST_INT_WDT`, `ESP_RST_TASK_WDT`, `ESP_RST_WDT`; nRF52 `RESETREAS` lockup or watchdog, read from `readResetReason()`, the value the Adafruit core captured before it cleared the register) counts once. A plain boot, power cycle or USB reset never increments it. When three panics are stored in a row the next boot moves `/mk` to `/mk.bad`, starts without records and sets the storage fault; a core run of 10 minutes clears the counter. If the move fails, the core refuses to start rather than mixing old and new records. The firmware marks bit 0 of the storage fault in OK `HELLO` and `STATUS` replies while the fault is set, so the app sees it without new settings. This is the panic loop guard of [core interface, how the fork uses it](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/core-interface.md#how-the-fork-uses-it).

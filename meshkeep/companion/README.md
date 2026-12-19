# Companion

Glue logic for the companion firmware that needs no Arduino or radio, so it runs on the host. Host tests are in `meshkeep/test/companion_test.cpp`, run by `meshkeep/test/run.sh`.

## Tap

`tap.h` and `tap.cpp` implement the per-link tap around one client connection as [companion protocol, session](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/companion-protocol.md#session) requires. Each `mk_tap` carries the link's transport and client ID, whether a session is open, the last connected state, and at most one held outgoing frame.

`mk_tap_route(frame, len, is_meshkeep)` returns `MK_TAP_SWALLOW` for a Meshkeep frame (an accepted `HELLO` opens the link's session), `MK_TAP_PASS` for any other stock frame, or `MK_TAP_PASS_END` for a stock frame whose first byte is `CMD_APP_START` (1) or `CMD_DEVICE_QUERY` (22); that frame passes upstream, the link's session is closed and its held frame is dropped. `mk_tap_connected(now_connected)` records the link's connected state and returns 1 when a drop ends an open session, dropping its held frame. Neither touches another link.

`mk_tap_hold` holds one outgoing frame (bytes and `mk_proto_poll` flags) while the link is connected and nothing is held. `mk_tap_take(busy)` returns the held frame only when the link is connected and not busy, then clears it, so at most one frame goes out per pass. Replies go out whether or not a session is open; the core only produces pushes while a session is open.

## Clock

`clock.h` and `clock.cpp` implement the firmware side of the Meshkeep clock rule in [companion protocol, SET_CLOCK](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/companion-protocol.md#set_clock-0x03) and [core interface, how the fork uses it](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/core-interface.md#how-the-fork-uses-it). `mk_clock_rtc_counts(rtc_now, build_unix, saw_set)` returns 1 when the RTC counts as set: a wrapper round the RTC saw `setCurrentTime` since boot, or the RTC reads strictly later than the image's build time. Otherwise the firmware passes `unix_s` 0. `mk_clock_forward(rtc_now, taken)` returns the new RTC value when the time taken from `mk_clock_take` is later than the current RTC, else 0 for no change, so MeshCore's RTC moves forwards only.

## Transmit priority

`meshkeep/depot/glue.cpp` `mk_tx_priority` sends `MK_TX_MEMBER` at priority 1, the priority upstream's `Mesh::sendFlood` gives a companion's own channel message, while depot classes keep 0xF0 plus their class ([core interface, how the fork uses it](https://github.com/meshkeep/meshkeep-spec/blob/main/docs/core-interface.md#how-the-fork-uses-it)).

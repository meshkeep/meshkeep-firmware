// The Meshkeep companion core hooks used by main.cpp through
// MkCompanionMesh and MkSerialTap. Everything runs in the loop task; the
// core stays off and the image behaves as a stock companion on any start
// failure.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "meshkeep.h"

class MkRtc;
class MkSerialTap;

// D9 free-space check: the journal files already on the filesystem hold
// space the journal will reuse, so count their current sizes as available
// beside the filesystem's free bytes. A full journal must not switch the
// companion off.
static inline bool mk_companion_journal_space_ok(uint32_t fs_free, uint32_t journal0, uint32_t journal1,
                                                 uint32_t need) {
  return (uint64_t)fs_free + journal0 + journal1 >= (uint64_t)need;
}

// Wiring before mk_companion_begin: the RTC wrapper for the core's clock
// and the serial taps for mk_proto_poll's replies and pushes.
void mk_companion_set_rtc(MkRtc *rtc);
void mk_companion_add_tap(MkSerialTap *tap);

// Starts the core or leaves it off, saying why in one meshkeep: line.
void mk_companion_begin(const uint8_t own_prefix[4]);

// Every loop pass: tick at the deadline, drain outputs writing records,
// drain mk_proto_poll into the taps, take SET_CLOCK and note the heap.
void mk_companion_loop();

// Radio hooks: every raw packet from logRxRaw, the next packet to send
// from MkCompanionMesh::feedMember, and the transmitted command from
// logTx.
void mk_companion_rx(const uint8_t *raw, int len, float snr, float rssi);
int mk_companion_poll_tx(uint8_t *buf, size_t cap, size_t *len, uint8_t *tx_class,
                         uint32_t *handle, int *has_handle);
void mk_companion_transmitted(uint32_t handle);

// Tap support: 1 while the core runs; one frame from a client link (1 if
// the core took it as a Meshkeep frame, 0 for a stock frame); end of a
// link's session.
int mk_companion_running();
int mk_companion_proto_rx(uint8_t transport, uint8_t client, const uint8_t *frame, size_t len);
void mk_companion_proto_end(uint8_t transport, uint8_t client);

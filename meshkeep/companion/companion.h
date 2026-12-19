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

// Panic loop guard (core interface, how the fork uses it): a boot counter
// file under /mk counts boots that end before the core has run 10 minutes.
// Each boot stores the next count; when three short boots are stored in a
// row the next boot moves /mk aside to /mk.bad, starts without records and
// sets the storage fault. A 10 minute run clears the counter.
#define MK_PANIC_LIMIT 3
#define MK_PANIC_RUN_MS (10ULL * 60ULL * 1000ULL)

// Stored count (three short boots in a row) trips the next boot.
static inline int mk_panic_guard_trip(uint8_t stored) {
  return stored >= MK_PANIC_LIMIT;
}

// The count stored for the current boot: the previous stored count plus one,
// saturating at 255.
static inline uint8_t mk_panic_guard_next(uint8_t stored) {
  return stored < 255 ? (uint8_t)(stored + 1) : 255;
}

// True once the core has run for 10 minutes since it started.
static inline int mk_panic_guard_clear(uint64_t core_run_ms) {
  return core_run_ms >= MK_PANIC_RUN_MS;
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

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

// Journal open with its fallback (ADR 0039). `init` runs mk_init. A store
// failure (MK_ERR_STORAGE) on a raw NOR journal means the journal region
// could not be read, so `wipe` erases that region only and `init` runs once
// more; the core then starts a new journal and the phone gets GAP. Records
// and channels are kept. Any other result, and a failed wipe, is returned as
// it is. `*wiped` says whether the region was wiped.
typedef int32_t (*mk_companion_init_fn)(void *ctx);
typedef int32_t (*mk_companion_wipe_fn)(void *ctx);
static inline int32_t mk_companion_init_journal(mk_companion_init_fn init, mk_companion_wipe_fn wipe, void *ctx,
                                                bool *wiped) {
  *wiped = false;
  int32_t r = init(ctx);
  if (r != MK_ERR_STORAGE) return r;
  if (wipe(ctx) != 0) return r;
  *wiped = true;
  return init(ctx);
}

// Panic loop guard (core interface, how the fork uses it): a boot counter
// file under /mk counts panics before the core has run 10 minutes. A panic
// hook stores the incremented count; a reset reason of panic or watchdog
// counts once at the next boot. A plain boot does not increment it, so a
// normal power cycle or USB reset never trips the guard. When three panics
// are stored in a row the next boot moves /mk aside to /mk.bad, starts
// without records and shows the storage fault. A 10 minute core run clears
// the counter.
#define MK_PANIC_LIMIT 3
#define MK_PANIC_RUN_MS (10ULL * 60ULL * 1000ULL)

// Stored count (three panics in a row) trips the next boot.
static inline int mk_panic_guard_trip(uint8_t stored) {
  return stored >= MK_PANIC_LIMIT;
}

// True once the core has run for 10 minutes since it started.
static inline int mk_panic_guard_clear(uint64_t core_run_ms) {
  return core_run_ms >= MK_PANIC_RUN_MS;
}

// The count stored by a panic, saturating at 255. A panic after a 10 minute
// run clears the count instead of adding to it.
static inline uint8_t mk_panic_guard_panic(uint8_t stored, uint64_t core_run_ms) {
  if (mk_panic_guard_clear(core_run_ms)) return 0;
  return stored < 255 ? (uint8_t)(stored + 1) : 255;
}

// One boot from the stored count. `reset_was_panic` is 1 when the reset
// reason was a panic or watchdog. Returns 1 to move /mk aside. A plain boot
// (reset_was_panic 0) leaves the count untouched.
static inline int mk_panic_guard_boot(uint8_t *stored, int reset_was_panic) {
  if (reset_was_panic) *stored = mk_panic_guard_panic(*stored, 0);
  return mk_panic_guard_trip(*stored);
}

// nRF52 POWER->RESETREAS capture bits: watchdog (DOG, bit 1) and CPU lockup
// (LOCKUP, bit 3). The Adafruit core captures the register before it clears
// it in init(); companion.cpp passes that captured value here.
#define MK_PANIC_NRF_RESET_DOG (1u << 1)
#define MK_PANIC_NRF_RESET_LOCKUP (1u << 3)

static inline int mk_panic_guard_nrf_reset(uint32_t captured) {
  return (captured & (MK_PANIC_NRF_RESET_DOG | MK_PANIC_NRF_RESET_LOCKUP)) != 0;
}

// Marks bit 0 (storage fault) in an OK HELLO or STATUS response from the
// companion sub-protocol server when the firmware holds a storage fault. A
// response frame is 0x50, op, tag, status, body; HELLO's faults byte is at
// frame offset 30 and STATUS's at 43 (companion protocol, HELLO and STATUS).
// Returns 1 if the fault byte was marked, else 0.
static inline int mk_companion_mark_storage_fault(uint8_t *frame, size_t len) {
  if (frame == NULL || len < 4 || frame[0] != 0x50 || frame[3] != 0) return 0;
  if (frame[1] == 0x01 && len >= 31) {
    frame[30] |= 1;
    return 1;
  }
  if (frame[1] == 0x02 && len >= 44) {
    frame[43] |= 1;
    return 1;
  }
  return 0;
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

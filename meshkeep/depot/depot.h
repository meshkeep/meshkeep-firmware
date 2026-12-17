// The depot role on the repeater (meshkeep-spec#72): owns the core node,
// its records, the store device and the provisioning frames on USB serial.
// Everything here runs in the loop task; the core is never called from a
// callback.
#pragma once

#include <stddef.h>
#include <stdint.h>

// After the repeater's begin(). Starts the core, or leaves the depot off
// and says why on serial.
void mk_depot_begin(const uint8_t own_prefix[4]);

// Every pass of the loop: due ticks, outputs, records and replies.
void mk_depot_loop();

// Every raw packet the radio decodes (from logRxRaw).
void mk_depot_rx(const uint8_t *raw, int len, float snr, float rssi);

// The next packet to transmit, if one is due: 1 and the packet, else 0.
int mk_depot_poll_tx(uint8_t *buf, size_t cap, size_t *len, uint8_t *tx_class);

// Serial port: a complete frame, a CLI line (which ends the session), a DTR
// drop (which also ends it).
void mk_depot_frame(const uint8_t *frame, size_t len);
void mk_depot_session_end();

// The WiFi channel for the access point: the depot's ESP-NOW channel, else 1.
uint8_t mk_depot_wifi_channel();

// The core's side of the /mk WebSocket, for mkweb_begin.
struct mkweb_core;
const mkweb_core *mk_depot_web();

// A CLI line starting "meshkeep". Prints its answer; returns true if handled.
bool mk_depot_command(const char *line);

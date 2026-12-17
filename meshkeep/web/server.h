// The ESP32 web server (meshkeep-spec#197): port 80, `/` and the `/mk`
// WebSocket, on while the access point is on. Frames and sessions follow
// ws.h; everything the core sees is called from the loop task.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "ws.h"

// The host's side: the core, or a stand-in when it is off.
struct mkweb_core {
  // One whole frame from WebSocket `client` on `transport`. Replies go back
  // with mkweb_send.
  void (*rx)(uint8_t transport, uint8_t client, const uint8_t *frame, size_t len);
  // The WebSocket closed: end its session.
  void (*end)(uint8_t transport, uint8_t client);
};

#if defined(ESP32)

// At boot. The server itself starts and stops with the access point.
void mkweb_begin(const mkweb_core *core);

// Every pass of the loop: start or stop, frames in, keepalive.
void mkweb_loop();

// A reply for (transport, client). False if that WebSocket has gone.
bool mkweb_send(uint8_t transport, uint8_t client, const uint8_t *frame, size_t len);

#else

inline void mkweb_begin(const mkweb_core *) {}
inline void mkweb_loop() {}
inline bool mkweb_send(uint8_t, uint8_t, const uint8_t *, size_t) { return false; }

#endif

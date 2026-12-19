/* Companion tap glue: per-link session state and the one-frame-per-pass
 * outgoing rule. Plain C++11, no Arduino. Host-tested by
 * meshkeep/test/companion_test.cpp. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "meshkeep.h"

/* ---- Per-link tap (companion protocol, session) ----
 * One tap wraps one client connection (transport and client ID). A Meshkeep
 * frame is swallowed by the firmware; a stock frame passes to upstream. An
 * accepted Meshkeep HELLO opens the link's session. A stock CMD_APP_START
 * (1) or CMD_DEVICE_QUERY (22) passes upstream, closes that link's session
 * and drops its held outgoing frame. A disconnect ends only that link's
 * session and drops its held frame. At most one outgoing frame is held per
 * link, and it goes out only when the link is connected and not busy. */

enum mk_tap_result {
  MK_TAP_SWALLOW = 0,  /* a Meshkeep frame: do not pass to upstream */
  MK_TAP_PASS = 1,     /* a stock frame: pass untouched */
  MK_TAP_PASS_END = 2, /* a stock handshake frame: pass, session closed */
};

/* Stock companion command codes that end a Meshkeep session. */
#define MK_TAP_CMD_APP_START 1
#define MK_TAP_CMD_DEVICE_QUERY 22

struct mk_tap {
  uint8_t transport;    /* MK_TRANSPORT_* */
  uint8_t client;       /* host's client ID on that transport */
  uint8_t session_open; /* 1 while this link has an open Meshkeep session */
  uint8_t connected;    /* last connected state given to mk_tap_connected */
  uint16_t held_len;    /* 0 when no outgoing frame is held */
  uint8_t held_flags;   /* flags from mk_proto_poll for the held frame */
  uint8_t held[MK_PROTO_FRAME_MAX];
};

void mk_tap_init(struct mk_tap *t, uint8_t transport, uint8_t client);

/* Routes one received frame. `is_meshkeep` is mk_proto_rx's result. Returns
 * MK_TAP_SWALLOW, MK_TAP_PASS or MK_TAP_PASS_END. */
int mk_tap_route(struct mk_tap *t, const uint8_t *frame, size_t len, int is_meshkeep);

/* Records the link's connected state. Returns 1 if an open session ended
 * (the caller then calls mk_proto_session_end for this link), else 0. A drop
 * also discards any held outgoing frame. */
int mk_tap_connected(struct mk_tap *t, int now_connected);

/* Holds one outgoing frame while the link is connected and nothing is held.
 * Returns 1 if held, 0 if not. */
int mk_tap_hold(struct mk_tap *t, const uint8_t *frame, size_t len, uint8_t flags);

/* Takes the held frame for this pass. Returns 1 and fills the frame, length
 * and flags only when not busy, connected and a frame is held; otherwise 0.
 * Replies go out whether or not a session is open. At most one frame goes
 * out per pass. */
int mk_tap_take(struct mk_tap *t, int busy, uint8_t *frame, size_t cap, size_t *len, uint8_t *flags);

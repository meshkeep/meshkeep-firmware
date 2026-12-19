#include "tap.h"

#include <string.h>

/* Companion sub-protocol codes (companion-protocol.md, codes and HELLO). */
#define MK_TAP_CMD_MESHKEEP 0xD0
#define MK_TAP_OP_HELLO 0x01

void mk_tap_init(struct mk_tap *t, uint8_t transport, uint8_t client) {
  memset(t, 0, sizeof *t);
  t->transport = transport;
  t->client = client;
}

/* HELLO acceptance as proto::Server::hello checks it: magic MK, protocol
 * version >= 1, frame budget 64 to 173, whole frame within 173 bytes. */
static int hello_accepted(const uint8_t *frame, size_t len) {
  if (len < 8 || len > MK_PROTO_FRAME_MAX) return 0;
  if (frame[0] != MK_TAP_CMD_MESHKEEP || frame[1] != MK_TAP_OP_HELLO) return 0;
  if (frame[3] != 'M' || frame[4] != 'K') return 0;
  if (frame[5] < 1) return 0;
  return frame[7] >= 64 && frame[7] <= 173;
}

int mk_tap_route(struct mk_tap *t, const uint8_t *frame, size_t len, int is_meshkeep) {
  if (is_meshkeep) {
    /* Only an accepted HELLO opens a session on this link; other Meshkeep
     * frames keep the link's session state as it is. */
    if (frame != NULL && hello_accepted(frame, len)) t->session_open = 1;
    return MK_TAP_SWALLOW;
  }
  if (frame != NULL && len >= 1 &&
      (frame[0] == MK_TAP_CMD_APP_START || frame[0] == MK_TAP_CMD_DEVICE_QUERY)) {
    t->session_open = 0;
    t->held_len = 0;
    return MK_TAP_PASS_END;
  }
  return MK_TAP_PASS;
}

int mk_tap_connected(struct mk_tap *t, int now_connected) {
  int now = now_connected ? 1 : 0;
  if (now == (int)t->connected) return 0;
  t->connected = (uint8_t)now;
  if (now) return 0;  /* a new connection does not open a session by itself */
  t->held_len = 0;
  if (!t->session_open) return 0;
  t->session_open = 0;
  return 1;
}

int mk_tap_hold(struct mk_tap *t, const uint8_t *frame, size_t len, uint8_t flags) {
  if (!t->connected) return 0;
  if (t->held_len != 0) return 0;
  if (frame == NULL || len == 0 || len > sizeof t->held) return 0;
  memcpy(t->held, frame, len);
  t->held_len = (uint16_t)len;
  t->held_flags = flags;
  return 1;
}

int mk_tap_take(struct mk_tap *t, int busy, uint8_t *frame, size_t cap, size_t *len, uint8_t *flags) {
  if (busy || !t->connected) return 0;
  if (t->held_len == 0) return 0;
  if (frame == NULL || cap < t->held_len) return 0;
  memcpy(frame, t->held, t->held_len);
  if (len != NULL) *len = t->held_len;
  if (flags != NULL) *flags = t->held_flags;
  t->held_len = 0;
  return 1;
}

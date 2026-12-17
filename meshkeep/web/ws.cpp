// See ws.h.
#include "ws.h"

#include <string.h>

uint8_t mkws_transport(uint8_t netif) {
  return netif == 1 ? MKWS_TRANSPORT_OWN_AP : MKWS_TRANSPORT_STATION;
}

// ---- Server task ----

void mkws_admit_init(struct mkws_gate *a) {
  for (int i = 0; i < MKWS_MAX; i++) a->fd[i] = -1;
}

int mkws_admit(struct mkws_gate *a, int fd) {
  if (mkws_slot_of(a, fd) >= 0) return mkws_slot_of(a, fd);
  for (int i = 0; i < MKWS_MAX; i++) {
    if (a->fd[i] < 0) {
      a->fd[i] = fd;
      return i;
    }
  }
  return -1;
}

int mkws_slot_of(const struct mkws_gate *a, int fd) {
  if (fd < 0) return -1;
  for (int i = 0; i < MKWS_MAX; i++) {
    if (a->fd[i] == fd) return i;
  }
  return -1;
}

int mkws_release(struct mkws_gate *a, int fd) {
  int i = mkws_slot_of(a, fd);
  if (i >= 0) a->fd[i] = -1;
  return i;
}

enum { OP_BINARY = 0x2, OP_CLOSE = 0x8, OP_PING = 0x9, OP_PONG = 0xA };

int mkws_classify(int slot, uint8_t opcode, bool fin, size_t len) {
  if (slot < 0 || slot >= MKWS_MAX) return MKWS_TOO_BIG;  // not admitted: close
  if (opcode >= 0x8) {  // control frames
    if (len > MKWS_CONTROL_MAX) return MKWS_TOO_BIG;
    switch (opcode) {
      case OP_PING:
        return MKWS_PING;
      case OP_PONG:
        return MKWS_PONG;
      case OP_CLOSE:
        return MKWS_CLOSE;
      default:
        return MKWS_DROP;
    }
  }
  if (len > MKWS_READ_MAX) return MKWS_TOO_BIG;
  // Continuations and text are dropped; so is a binary frame without FIN,
  // and the continuations after it.
  if (opcode != OP_BINARY || !fin) return MKWS_DROP;
  return len >= 1 && len <= MKWS_FRAME_MAX ? MKWS_DELIVER : MKWS_DROP;
}

bool mkws_client_ok(const uint32_t *peers, size_t n, uint32_t peer) {
  unsigned held = 0;
  for (size_t i = 0; i < n; i++) held += peers[i] == peer ? 1 : 0;
  return held < MKWS_PER_CLIENT;
}

bool mkws_frame_room(unsigned spaces) {
  return spaces > MKWS_EVENT_RESERVE;
}

bool mkws_post_wait(bool (*send)(void *ctx), void *ctx, const volatile bool *stopping) {
  while (!send(ctx)) {
    if (*stopping) return false;
  }
  return true;
}

// ---- Loop task ----

unsigned mkws_drain(bool (*next)(void *ctx), void *ctx) {
  unsigned n = 0;
  while (n < MKWS_EVENTS_PER_PASS && next(ctx)) n++;
  return n;
}

void mkws_table_init(struct mkws_table *t) {
  memset(t, 0, sizeof *t);
  for (int i = 0; i < MKWS_MAX; i++) t->s[i].fd = -1;
}

bool mkws_open(struct mkws_table *t, int slot, int fd, uint8_t transport, uint64_t now, uint8_t *stale_transport) {
  if (slot < 0 || slot >= MKWS_MAX) return false;
  struct mkws_session *s = &t->s[slot];
  bool stale = s->open;
  if (stale) *stale_transport = s->transport;
  s->open = true;
  s->closing = false;
  s->fd = fd;
  s->transport = transport;
  s->heard = now;
  s->next_ping = now + MKWS_PING_MS;
  return stale;
}

bool mkws_heard(struct mkws_table *t, int slot, uint64_t now) {
  if (slot < 0 || slot >= MKWS_MAX || !t->s[slot].open) return false;
  t->s[slot].heard = now;
  return true;
}

bool mkws_close(struct mkws_table *t, int slot, uint8_t *transport) {
  if (slot < 0 || slot >= MKWS_MAX || !t->s[slot].open) return false;
  *transport = t->s[slot].transport;
  t->s[slot].open = false;
  t->s[slot].closing = false;
  t->s[slot].fd = -1;
  return true;
}

int mkws_route(const struct mkws_table *t, uint8_t transport, uint8_t client) {
  if (client >= MKWS_MAX) return -1;
  const struct mkws_session *s = &t->s[client];
  if (!s->open || s->closing || s->transport != transport) return -1;
  return s->fd;
}

unsigned mkws_count(const struct mkws_table *t) {
  unsigned n = 0;
  for (int i = 0; i < MKWS_MAX; i++) n += t->s[i].open ? 1 : 0;
  return n;
}

int mkws_due(struct mkws_table *t, uint64_t now, int *slot) {
  for (int i = 0; i < MKWS_MAX; i++) {
    struct mkws_session *s = &t->s[i];
    if (!s->open || s->closing) continue;
    if (now - s->heard >= MKWS_DEAD_MS) {
      s->closing = true;
      *slot = i;
      return MKWS_ACT_DEAD;
    }
    if (now >= s->next_ping) {
      s->next_ping = now + MKWS_PING_MS;
      *slot = i;
      return MKWS_ACT_PING;
    }
  }
  return MKWS_ACT_NONE;
}

void mkws_close_failed(struct mkws_table *t, int slot) {
  if (slot >= 0 && slot < MKWS_MAX && t->s[slot].open) t->s[slot].closing = false;
}

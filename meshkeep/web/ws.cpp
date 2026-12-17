// See ws.h.
#include "ws.h"

#include <string.h>

uint8_t mkws_transport(uint8_t netif) {
  return netif == 1 ? MKWS_TRANSPORT_OWN_AP : MKWS_TRANSPORT_STATION;
}

// ---- Server task ----

void mkws_admit_init(struct mkws_gate *a) {
  for (int i = 0; i < MKWS_MAX; i++) {
    a->fd[i] = -1;
    a->frag[i] = false;
  }
}

int mkws_admit(struct mkws_gate *a, int fd) {
  if (mkws_slot_of(a, fd) >= 0) return mkws_slot_of(a, fd);
  for (int i = 0; i < MKWS_MAX; i++) {
    if (a->fd[i] < 0) {
      a->fd[i] = fd;
      a->frag[i] = false;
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
  if (i >= 0) {
    a->fd[i] = -1;
    a->frag[i] = false;
  }
  return i;
}

enum { OP_CONTINUE = 0x0, OP_TEXT = 0x1, OP_BINARY = 0x2, OP_CLOSE = 0x8, OP_PING = 0x9, OP_PONG = 0xA };

int mkws_classify(struct mkws_gate *a, int slot, uint8_t opcode, bool fin, size_t len) {
  if (slot < 0 || slot >= MKWS_MAX) return MKWS_TOO_BIG;  // not admitted: close
  switch (opcode) {
    case OP_PING:
      return len <= 125 ? MKWS_PING : MKWS_TOO_BIG;  // RFC 6455: control payloads are at most 125
    case OP_PONG:
      return MKWS_PONG;
    case OP_CLOSE:
      return MKWS_CLOSE;
    default:
      break;
  }
  if (len > MKWS_READ_MAX) return MKWS_TOO_BIG;
  switch (opcode) {
    case OP_CONTINUE:
      if (fin) a->frag[slot] = false;
      return MKWS_DROP;
    case OP_TEXT:
      a->frag[slot] = !fin;
      return MKWS_DROP;
    case OP_BINARY:
      if (!fin) {
        a->frag[slot] = true;
        return MKWS_DROP;
      }
      a->frag[slot] = false;
      return len >= 1 && len <= MKWS_FRAME_MAX ? MKWS_DELIVER : MKWS_DROP;
    default:
      return MKWS_DROP;
  }
}

// ---- Loop task ----

void mkws_table_init(struct mkws_table *t) {
  memset(t, 0, sizeof *t);
  for (int i = 0; i < MKWS_MAX; i++) t->s[i].fd = -1;
}

void mkws_open(struct mkws_table *t, int slot, int fd, uint8_t transport, uint64_t now) {
  if (slot < 0 || slot >= MKWS_MAX) return;
  struct mkws_session *s = &t->s[slot];
  s->open = true;
  s->closing = false;
  s->fd = fd;
  s->transport = transport;
  s->heard = now;
  s->next_ping = now + MKWS_PING_MS;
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

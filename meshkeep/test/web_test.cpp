// Host test of meshkeep/web/ws.cpp: the /mk frame and session rules, driven
// through a fake socket layer and a fake core. Times are given, never read.
#include <stdio.h>
#include <string.h>

#include "ws.h"

static int failures;
#define CHECK(c)                                                    \
  do {                                                              \
    if (!(c)) {                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);           \
      failures++;                                                   \
    }                                                               \
  } while (0)

enum { OP_CONT = 0, OP_TEXT = 1, OP_BIN = 2, OP_CLOSE = 8, OP_PING = 9, OP_PONG = 10 };

// The core as the loop task sees it.
struct fake_core {
  int frames;
  uint8_t last_transport, last_client;
  size_t last_len;
  int ends;
  uint8_t end_transport, end_client;
};

// The server task and the loop task glued as server.cpp glues them, with the
// queue between them taken as immediate.
struct fake_server {
  mkws_gate gate;
  mkws_table table;
  fake_core core;
  uint16_t closed_with[16];  // close code sent per fd, 0 if none
  bool closed[16];
  int pongs;
};

static void server_init(fake_server *s) {
  memset(s, 0, sizeof *s);
  mkws_admit_init(&s->gate);
  mkws_table_init(&s->table);
}

static void server_close(fake_server *s, int fd) {
  s->closed[fd] = true;
  int slot = mkws_release(&s->gate, fd);
  uint8_t transport;
  if (slot >= 0 && mkws_close(&s->table, slot, &transport)) {
    s->core.ends++;
    s->core.end_transport = transport;
    s->core.end_client = (uint8_t)slot;
  }
}

// A WebSocket handshake on `fd`, reached through `netif`.
static int server_open(fake_server *s, int fd, uint8_t netif, uint64_t now) {
  int slot = mkws_admit(&s->gate, fd);
  if (slot < 0) {
    s->closed_with[fd] = MKWS_CLOSE_BUSY;
    server_close(s, fd);
    return -1;
  }
  mkws_open(&s->table, slot, fd, mkws_transport(netif), now);
  return slot;
}

static void server_frame(fake_server *s, int fd, uint8_t op, bool fin, size_t len, uint64_t now) {
  int slot = mkws_slot_of(&s->gate, fd);
  switch (mkws_classify(&s->gate, slot, op, fin, len)) {
    case MKWS_DELIVER:
      if (mkws_heard(&s->table, slot, now)) {
        s->core.frames++;
        s->core.last_transport = s->table.s[slot].transport;
        s->core.last_client = (uint8_t)slot;
        s->core.last_len = len;
      }
      break;
    case MKWS_PING:
      s->pongs++;
      break;
    case MKWS_PONG:
      mkws_heard(&s->table, slot, now);
      break;
    case MKWS_CLOSE:
    case MKWS_TOO_BIG:
      server_close(s, fd);
      break;
    default:
      break;
  }
}

static void test_transport() {
  CHECK(mkws_transport(1) == MKWS_TRANSPORT_OWN_AP);
  CHECK(mkws_transport(2) == MKWS_TRANSPORT_STATION);
  CHECK(mkws_transport(0) == MKWS_TRANSPORT_STATION);  // unknown is never trusted
}

static void test_frames() {
  fake_server s;
  server_init(&s);
  CHECK(server_open(&s, 5, 1, 0) == 0);
  server_frame(&s, 5, OP_BIN, true, 3, 1);
  CHECK(s.core.frames == 1 && s.core.last_len == 3);
  CHECK(s.core.last_transport == MKWS_TRANSPORT_OWN_AP && s.core.last_client == 0);
  server_frame(&s, 5, OP_BIN, true, MKWS_FRAME_MAX, 2);  // 176: kept
  CHECK(s.core.frames == 2);
  server_frame(&s, 5, OP_BIN, true, MKWS_FRAME_MAX + 1, 3);  // oversize: dropped
  server_frame(&s, 5, OP_BIN, true, 0, 4);                   // empty: dropped
  server_frame(&s, 5, OP_TEXT, true, 10, 5);                 // text: ignored
  CHECK(s.core.frames == 2);
  // A message in fragments is dropped whole, then frames flow again.
  server_frame(&s, 5, OP_BIN, false, 10, 6);
  server_frame(&s, 5, OP_PING, true, 4, 7);  // a control frame between fragments
  server_frame(&s, 5, OP_CONT, false, 10, 8);
  server_frame(&s, 5, OP_CONT, true, 10, 9);
  CHECK(s.core.frames == 2 && s.pongs == 1);
  CHECK(!s.gate.frag[0]);
  server_frame(&s, 5, OP_BIN, true, 7, 10);
  CHECK(s.core.frames == 3 && s.core.last_len == 7);
  // Text in fragments too.
  server_frame(&s, 5, OP_TEXT, false, 10, 11);
  CHECK(s.gate.frag[0]);
  server_frame(&s, 5, OP_CONT, true, 10, 12);
  CHECK(!s.gate.frag[0] && s.core.frames == 3);
  // Too large to skip: the socket closes and the session ends.
  server_frame(&s, 5, OP_BIN, true, MKWS_READ_MAX + 1, 13);
  CHECK(s.closed[5] && s.core.ends == 1);
  // A ping over 125 bytes breaks RFC 6455.
  mkws_gate g;
  mkws_admit_init(&g);
  CHECK(mkws_admit(&g, 3) == 0);
  CHECK(mkws_classify(&g, 0, OP_PING, true, 126) == MKWS_TOO_BIG);
  CHECK(mkws_classify(&g, 0, 0x3, true, 4) == MKWS_DROP);  // reserved opcode
  CHECK(mkws_classify(&g, -1, OP_BIN, true, 4) == MKWS_TOO_BIG);  // not admitted
}

static void test_sessions() {
  fake_server s;
  server_init(&s);
  CHECK(server_open(&s, 4, 1, 0) == 0);
  CHECK(server_open(&s, 6, 2, 0) == 1);  // from the station: untrusted
  CHECK(mkws_count(&s.table) == 2);
  // A third gets 1013 and never reaches the core.
  CHECK(server_open(&s, 7, 1, 0) == -1);
  CHECK(s.closed_with[7] == MKWS_CLOSE_BUSY && s.closed[7]);
  CHECK(s.core.ends == 0);
  // Replies go to their own socket, by transport and client.
  CHECK(mkws_route(&s.table, MKWS_TRANSPORT_OWN_AP, 0) == 4);
  CHECK(mkws_route(&s.table, MKWS_TRANSPORT_STATION, 1) == 6);
  CHECK(mkws_route(&s.table, MKWS_TRANSPORT_OWN_AP, 1) == -1);
  CHECK(mkws_route(&s.table, MKWS_TRANSPORT_OWN_AP, 9) == -1);
  server_frame(&s, 6, OP_BIN, true, 5, 1);
  CHECK(s.core.last_transport == MKWS_TRANSPORT_STATION && s.core.last_client == 1);
  // Close ends the session once, with its transport and client.
  server_frame(&s, 4, OP_CLOSE, true, 2, 2);
  CHECK(s.core.ends == 1 && s.core.end_transport == MKWS_TRANSPORT_OWN_AP && s.core.end_client == 0);
  CHECK(mkws_route(&s.table, MKWS_TRANSPORT_OWN_AP, 0) == -1);
  server_close(&s, 4);  // the server's own close callback after ours
  CHECK(s.core.ends == 1);
  CHECK(!mkws_heard(&s.table, 0, 3));
  // The freed slot takes the next socket.
  CHECK(server_open(&s, 8, 1, 4) == 0);
  CHECK(mkws_route(&s.table, MKWS_TRANSPORT_OWN_AP, 0) == 8);
  CHECK(mkws_count(&s.table) == 2);
  // A page fetch socket closing holds no slot and ends nothing.
  server_close(&s, 9);
  CHECK(s.core.ends == 1);
}

static void test_keepalive() {
  mkws_table t;
  mkws_table_init(&t);
  mkws_open(&t, 0, 4, MKWS_TRANSPORT_OWN_AP, 1000);
  int slot = -1;
  CHECK(mkws_due(&t, 1000 + MKWS_PING_MS - 1, &slot) == MKWS_ACT_NONE);
  CHECK(mkws_due(&t, 1000 + MKWS_PING_MS, &slot) == MKWS_ACT_PING && slot == 0);
  CHECK(mkws_due(&t, 1000 + MKWS_PING_MS, &slot) == MKWS_ACT_NONE);  // once
  mkws_heard(&t, 0, 40000);                                          // the pong
  CHECK(mkws_due(&t, 61000, &slot) == MKWS_ACT_PING);
  CHECK(mkws_due(&t, 91000, &slot) == MKWS_ACT_PING);  // unanswered
  CHECK(mkws_due(&t, 100000 - 1, &slot) == MKWS_ACT_NONE);
  CHECK(mkws_due(&t, 100000, &slot) == MKWS_ACT_DEAD && slot == 0);  // 60 s since the pong
  CHECK(mkws_due(&t, 200000, &slot) == MKWS_ACT_NONE);               // closing: once
  CHECK(mkws_route(&t, MKWS_TRANSPORT_OWN_AP, 0) == -1);             // no replies to it
  CHECK(mkws_count(&t) == 1);                                        // until the close arrives
  uint8_t transport = 0;
  CHECK(mkws_close(&t, 0, &transport) && transport == MKWS_TRANSPORT_OWN_AP);
  CHECK(mkws_count(&t) == 0);
}

int main() {
  test_transport();
  test_frames();
  test_sessions();
  test_keepalive();
  if (failures) {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("web tests passed\n");
  return 0;
}

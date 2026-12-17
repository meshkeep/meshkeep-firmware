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
  uint8_t stale;
  if (mkws_open(&s->table, slot, fd, mkws_transport(netif), now, &stale)) {
    s->core.ends++;  // the session left by a close the loop never saw
    s->core.end_transport = stale;
    s->core.end_client = (uint8_t)slot;
  }
  return slot;
}

static void server_frame(fake_server *s, int fd, uint8_t op, bool fin, size_t len, uint64_t now) {
  int slot = mkws_slot_of(&s->gate, fd);
  switch (mkws_classify(slot, op, fin, len)) {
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
  server_frame(&s, 5, OP_BIN, true, 7, 10);
  CHECK(s.core.frames == 3 && s.core.last_len == 7);
  // Text in fragments too.
  server_frame(&s, 5, OP_TEXT, false, 10, 11);
  server_frame(&s, 5, OP_CONT, true, 10, 12);
  CHECK(s.core.frames == 3);
  // Too large to skip: the socket closes and the session ends.
  server_frame(&s, 5, OP_BIN, true, MKWS_READ_MAX + 1, 13);
  CHECK(s.closed[5] && s.core.ends == 1);
  CHECK(mkws_classify(0, 0x3, true, 4) == MKWS_DROP);       // reserved opcode
  CHECK(mkws_classify(-1, OP_BIN, true, 4) == MKWS_TOO_BIG);  // not admitted
}

// Control frames are at most 125 bytes (RFC 6455 5.5): a larger ping, pong
// or close never reaches the read buffer, it closes the socket. Nothing
// read can exceed MKWS_READ_MAX, the buffer's size.
static void test_control_limits() {
  const uint8_t ops[] = {OP_PING, OP_PONG, OP_CLOSE, 0xB};
  for (size_t i = 0; i < sizeof ops; i++) {
    CHECK(mkws_classify(0, ops[i], true, MKWS_CONTROL_MAX) != MKWS_TOO_BIG);
    CHECK(mkws_classify(0, ops[i], true, MKWS_CONTROL_MAX + 1) == MKWS_TOO_BIG);
    CHECK(mkws_classify(0, ops[i], true, 70000) == MKWS_TOO_BIG);
  }
  for (uint8_t op = 0; op < 16; op++) {
    for (size_t len = MKWS_READ_MAX - 1; len <= MKWS_READ_MAX + 2; len++) {
      int k = mkws_classify(0, op, true, len);
      CHECK(k == MKWS_TOO_BIG || len <= MKWS_READ_MAX);
    }
  }
  // An oversize pong closes the socket and ends the session.
  fake_server s;
  server_init(&s);
  server_open(&s, 4, 1, 0);
  server_frame(&s, 4, OP_PONG, true, 2000, 1);
  CHECK(s.closed[4] && s.core.ends == 1);
}

// A close the loop never saw must not hand that session to the next socket
// in the slot.
static void test_lost_close() {
  fake_server s;
  server_init(&s);
  CHECK(server_open(&s, 4, 1, 0) == 0);
  // The socket goes; the server task frees the slot but the loop misses it.
  mkws_release(&s.gate, 4);
  CHECK(server_open(&s, 9, 1, 10) == 0);
  CHECK(s.core.ends == 1 && s.core.end_transport == MKWS_TRANSPORT_OWN_AP && s.core.end_client == 0);
  CHECK(mkws_route(&s.table, MKWS_TRANSPORT_OWN_AP, 0) == 9);
  CHECK(mkws_count(&s.table) == 1);
  // A first open ends nothing.
  CHECK(server_open(&s, 11, 2, 20) == 1);
  CHECK(s.core.ends == 1);
}

static void test_queue_and_clients() {
  // Frames leave room for every open and close the slots can owe.
  CHECK(!mkws_frame_room(0));
  CHECK(!mkws_frame_room(MKWS_EVENT_RESERVE));
  CHECK(mkws_frame_room(MKWS_EVENT_RESERVE + 1));
  // One client address holds at most 4 of httpd's 7 sockets.
  const uint32_t peers[] = {0x0204a8c0, 0x0204a8c0, 0x0304a8c0, 0x0204a8c0};
  CHECK(mkws_client_ok(peers, 3, 0x0204a8c0));
  CHECK(mkws_client_ok(peers, 4, 0x0204a8c0));  // 3 held: one more
  const uint32_t full[] = {0x0204a8c0, 0x0204a8c0, 0x0204a8c0, 0x0204a8c0, 0x0304a8c0};
  CHECK(!mkws_client_ok(full, 5, 0x0204a8c0));
  CHECK(mkws_client_ok(full, 5, 0x0304a8c0));
  CHECK(mkws_client_ok(full, 0, 0x0204a8c0));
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
  uint8_t stale;
  CHECK(!mkws_open(&t, 0, 4, MKWS_TRANSPORT_OWN_AP, 1000, &stale));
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

// ---- Queue waits, drain budget, close retry ----

// A queue send that fails `fails` times, and sets `*stop` after `stop_after`
// tries (0: never).
struct fake_send {
  int tries;
  int fails;
  int stop_after;
  volatile bool *stop;
};

static bool try_send(void *ctx) {
  fake_send *f = (fake_send *)ctx;
  f->tries++;
  if (f->stop_after > 0 && f->tries >= f->stop_after) *f->stop = true;
  return f->tries > f->fails;
}

static void test_post_wait() {
  volatile bool stopping = false;
  // Room comes after a few steps: the open or close is queued.
  fake_send a = {0, 5, 0, &stopping};
  CHECK(mkws_post_wait(try_send, &a, &stopping));
  CHECK(a.tries == 6);
  // The queue stays full and the loop starts stopping the server, which
  // waits for this task: the wait gives up instead of deadlocking.
  stopping = false;
  fake_send b = {0, 1000000, 3, &stopping};
  CHECK(!mkws_post_wait(try_send, &b, &stopping));
  CHECK(b.tries == 3);
  // Already stopping: one try, then out.
  stopping = true;
  fake_send c = {0, 1000000, 0, &stopping};
  CHECK(!mkws_post_wait(try_send, &c, &stopping));
  CHECK(c.tries == 1);
}

static bool take_one(void *ctx) {
  int *left = (int *)ctx;
  if (*left == 0) return false;
  (*left)--;
  return true;
}

static void test_drain_budget() {
  // A flood of 20 frames is taken 8 per pass, so the radio keeps its turn.
  int left = 20;
  CHECK(mkws_drain(take_one, &left) == MKWS_EVENTS_PER_PASS && left == 12);
  CHECK(mkws_drain(take_one, &left) == 8 && left == 4);
  CHECK(mkws_drain(take_one, &left) == 4 && left == 0);
  CHECK(mkws_drain(take_one, &left) == 0);
}

static void test_close_retry() {
  mkws_table t;
  mkws_table_init(&t);
  uint8_t stale;
  mkws_open(&t, 1, 6, MKWS_TRANSPORT_OWN_AP, 0, &stale);
  int slot = -1;
  CHECK(mkws_due(&t, MKWS_DEAD_MS, &slot) == MKWS_ACT_DEAD && slot == 1);
  CHECK(mkws_due(&t, MKWS_DEAD_MS, &slot) == MKWS_ACT_NONE);
  mkws_close_failed(&t, 1);  // the close could not be queued
  CHECK(mkws_due(&t, MKWS_DEAD_MS + 1, &slot) == MKWS_ACT_DEAD && slot == 1);
  mkws_close_failed(&t, 0);  // nothing open there: no effect
  CHECK(mkws_due(&t, MKWS_DEAD_MS + 2, &slot) == MKWS_ACT_NONE);
}

int main() {
  test_transport();
  test_frames();
  test_sessions();
  test_keepalive();
  test_control_limits();
  test_lost_close();
  test_queue_and_clients();
  test_post_wait();
  test_drain_budget();
  test_close_retry();
  if (failures) {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("web tests passed\n");
  return 0;
}

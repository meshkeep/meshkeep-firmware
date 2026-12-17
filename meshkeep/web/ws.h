/* The /mk WebSocket's frame and session rules, with no Arduino, ESP-IDF or
 * socket code (meshkeep-spec web-interface.md, WebSocket; wire-format.md,
 * transport). Two halves, one per task:
 *
 * - the server task admits sockets (at most MKWS_MAX, the next is closed
 *   with 1013) and sorts each received frame;
 * - the loop task keeps the sessions the core sees, routes the core's
 *   replies to sockets and keeps them alive.
 *
 * Every time is given, never read. Host-tested by meshkeep/test/web_test.cpp. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define MKWS_MAX 2             /* WebSockets at once */
#define MKWS_FRAME_MAX 176     /* larger frames are dropped */
#define MKWS_READ_MAX 1024     /* larger messages cannot be read to skip them: the socket closes */
#define MKWS_CLOSE_BUSY 1013   /* a WebSocket beyond MKWS_MAX */
#define MKWS_CLOSE_GONE 1001   /* no answer to pings */
#define MKWS_CONTROL_MAX 125   /* RFC 6455 5.5: larger control frames close the socket */
#define MKWS_PER_CLIENT 4      /* sockets one client address may hold, of httpd's 7 */
#define MKWS_EVENT_RESERVE (2 * MKWS_MAX) /* queue room kept for opens and closes */
#define MKWS_EVENTS_PER_PASS 8 /* events the loop takes per pass, so a flood cannot starve the radio */
#define MKWS_POST_STEP_MS 10   /* opens and closes wait for queue room in steps this long */
#define MKWS_PING_MS 30000     /* a ping this often */
#define MKWS_DEAD_MS 60000     /* closed after this long without an answer */

/* mk_proto_rx transports (meshkeep.h). */
#define MKWS_TRANSPORT_OWN_AP 2
#define MKWS_TRANSPORT_STATION 3

/* The transport for a socket from its netif (MKW_NETIF_*: 1 the access
 * point, 2 the station). Anything not the radio's own access point is a
 * station: untrusted. */
uint8_t mkws_transport(uint8_t netif);

/* ---- Server task ---- */

struct mkws_gate {
  int fd[MKWS_MAX]; /* -1 when free */
};

void mkws_admit_init(struct mkws_gate *a);

/* A WebSocket handshake on `fd`. Its slot, which is the core's client ID,
 * or -1 if all are taken: close it with MKWS_CLOSE_BUSY. */
int mkws_admit(struct mkws_gate *a, int fd);

/* The slot of `fd`, or -1. */
int mkws_slot_of(const struct mkws_gate *a, int fd);

/* `fd` closed. Its slot, or -1 if it held none. */
int mkws_release(struct mkws_gate *a, int fd);

enum mkws_kind {
  MKWS_DROP = 0,    /* read it and drop it */
  MKWS_DELIVER = 1, /* one whole binary frame for the core */
  MKWS_PING = 2,    /* answer with a pong carrying the same payload */
  MKWS_PONG = 3,    /* the client is alive */
  MKWS_CLOSE = 4,   /* answer the close and close */
  MKWS_TOO_BIG = 5, /* close the socket */
};

/* Sorts a received frame of socket `slot` (-1 if not admitted) by opcode,
 * FIN bit and payload length. Binary messages of 1 to MKWS_FRAME_MAX bytes
 * in one frame are delivered; text, empty, oversize and fragmented messages
 * are dropped. A control frame over MKWS_CONTROL_MAX, or any frame over
 * MKWS_READ_MAX, closes the socket. */
int mkws_classify(int slot, uint8_t opcode, bool fin, size_t len);

/* A new connection from `peer` may open while the other open sockets come
 * from `peers` (n of them): one client holds at most MKWS_PER_CLIENT, so it
 * cannot take all of httpd's sockets. */
bool mkws_client_ok(const uint32_t *peers, size_t n, uint32_t peer);

/* Whether a frame may be queued for the loop with `spaces` free in the
 * queue. Opens and closes always have MKWS_EVENT_RESERVE left for them, and
 * wait for room rather than be lost. */
bool mkws_frame_room(unsigned spaces);

/* Tries `send` (one wait of MKWS_POST_STEP_MS; true once queued) until it
 * succeeds, or until `*stopping` is set, when the loop is stopping the
 * server and ends every session itself. False if it gave up. */
bool mkws_post_wait(bool (*send)(void *ctx), void *ctx, const volatile bool *stopping);

/* ---- Loop task ---- */

/* Takes up to MKWS_EVENTS_PER_PASS events with `next` (false when there are
 * none). Returns how many it took. */
unsigned mkws_drain(bool (*next)(void *ctx), void *ctx);

struct mkws_session {
  bool open;
  bool closing;
  int fd;
  uint8_t transport;
  uint64_t heard;     /* last frame or pong */
  uint64_t next_ping;
};

struct mkws_table {
  struct mkws_session s[MKWS_MAX];
};

void mkws_table_init(struct mkws_table *t);

/* A socket opened in `slot`. True if a session was still open there (its
 * close not yet seen), with its transport: end that core session first, so
 * the new socket never inherits it. */
bool mkws_open(struct mkws_table *t, int slot, int fd, uint8_t transport, uint64_t now, uint8_t *stale_transport);

/* A frame or pong from `slot`. False if no session is open there: drop the
 * frame. */
bool mkws_heard(struct mkws_table *t, int slot, uint64_t now);

/* `slot` closed. True if a session was open, with its transport: end the
 * core's session. */
bool mkws_close(struct mkws_table *t, int slot, uint8_t *transport);

/* The socket for a reply to (transport, client), or -1 if gone. */
int mkws_route(const struct mkws_table *t, uint8_t transport, uint8_t client);

/* Sessions open. */
unsigned mkws_count(const struct mkws_table *t);

enum mkws_action { MKWS_ACT_NONE = 0, MKWS_ACT_PING = 1, MKWS_ACT_DEAD = 2 };

/* The next keepalive action due, and its slot; call until NONE. A dead
 * session is marked closing: close its socket with MKWS_CLOSE_GONE, and
 * end the session when the close arrives. */
int mkws_due(struct mkws_table *t, uint64_t now, int *slot);

/* The close for a dead `slot` could not be sent: the next mkws_due call
 * reports it dead again. */
void mkws_close_failed(struct mkws_table *t, int slot);

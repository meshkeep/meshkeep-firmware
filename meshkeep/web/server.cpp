// See server.h. The rules are in ws.cpp, host-tested; this file is the
// ESP-IDF side. The server task only admits sockets, sorts frames and queues
// them; the loop task hands them to the core and sends its replies through
// httpd_queue_work.
#if defined(ESP32)

#include "server.h"

#include <Arduino.h>
#include <esp_http_server.h>
#include <esp_ota_ops.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <lwip/sockets.h>
#include <unistd.h>

#include "manager.h"
#include "page_gz.h"

enum { EV_OPEN, EV_FRAME, EV_CLOSE };

struct event {
  uint8_t kind;
  int8_t slot;
  uint8_t transport;
  uint8_t len;
  int fd;
  uint8_t data[MKWS_FRAME_MAX];
};

struct work {
  int fd;
  uint8_t type;  // httpd_ws_type_t
  bool close_after;
  uint16_t len;
  uint8_t data[MKWS_FRAME_MAX];
};

static const int QUEUE_LEN = 8;

static const mkweb_core *core_ops;
static QueueHandle_t events;
static httpd_handle_t server;
static char etag[24];  // "<16 hex>" from the image's ELF SHA-256: the build ID

// Server task only.
static mkws_gate admit;
static uint8_t rx_buf[MKWS_READ_MAX];

// Set by the server task, taken by the loop: a pong per slot, never lost.
static volatile bool pong_seen[MKWS_MAX];
// While the loop stops the server, closes are not queued: it ends every
// session itself, and a full queue must not hold the server task.
static volatile bool stopping;

// Loop task only.
static mkws_table table;
static unsigned reported = ~0u;

static uint64_t now_ms() {
  static uint32_t last;
  static uint64_t high;
  uint32_t m = millis();
  if (m < last) high += 1ULL << 32;
  last = m;
  return high | m;
}

// ---- Server task ----

// A frame only while the queue keeps room for every open and close; a
// dropped frame is resent by the client after its timeout.
static void post_frame(const event &e) {
  if (mkws_frame_room((unsigned)uxQueueSpacesAvailable(events))) xQueueSend(events, &e, 0);
}

static bool send_step(void *e) {
  return xQueueSend(events, e, pdMS_TO_TICKS(MKWS_POST_STEP_MS)) == pdTRUE;
}

// Opens and closes are never lost while the server runs: a lost close would
// hand its session, unlock included, to the next socket in the slot. They
// give up only once the loop is stopping the server, which waits for this
// task and ends every session itself.
static bool post_lossless(const event &e) {
  return mkws_post_wait(send_step, (void *)&e, &stopping);
}

// The client's address, IPv4 or IPv4-mapped; 0 if neither.
static uint32_t peer_of(int fd) {
  struct sockaddr_storage ss;
  socklen_t n = sizeof ss;
  if (getpeername(fd, (struct sockaddr *)&ss, &n) != 0) return 0;
  if (ss.ss_family == AF_INET) return ((struct sockaddr_in *)&ss)->sin_addr.s_addr;
  if (ss.ss_family == AF_INET6) return mkw_v4_mapped((const uint8_t *)&((struct sockaddr_in6 *)&ss)->sin6_addr);
  return 0;
}

// Every new connection: one client may hold at most MKWS_PER_CLIENT of the
// 7 sockets, since LRU purge is off.
static esp_err_t on_open(httpd_handle_t h, int fd) {
  uint32_t peer = peer_of(fd);
  if (peer == 0) return ESP_OK;
  int fds[7];
  size_t n = sizeof fds / sizeof fds[0];
  if (httpd_get_client_list(h, &n, fds) != ESP_OK) return ESP_OK;
  uint32_t peers[7];
  size_t k = 0;
  for (size_t i = 0; i < n && k < 7; i++) {
    if (fds[i] != fd) peers[k++] = peer_of(fds[i]);
  }
  return mkws_client_ok(peers, k, peer) ? ESP_OK : ESP_FAIL;
}

static void send_close(httpd_req_t *req, uint16_t code) {
  uint8_t body[2] = {(uint8_t)(code >> 8), (uint8_t)code};
  httpd_ws_frame_t f;
  memset(&f, 0, sizeof f);
  f.type = HTTPD_WS_TYPE_CLOSE;
  f.payload = body;
  f.len = sizeof body;
  httpd_ws_send_frame(req, &f);
}

static esp_err_t on_ws(httpd_req_t *req) {
  int fd = httpd_req_to_sockfd(req);
  if (req->method == HTTP_GET) {  // the handshake is done
    int slot = stopping ? -1 : mkws_admit(&admit, fd);
    if (slot < 0) {
      send_close(req, MKWS_CLOSE_BUSY);
      httpd_sess_trigger_close(req->handle, fd);
      return ESP_OK;
    }
    event e;
    memset(&e, 0, sizeof e);
    e.kind = EV_OPEN;
    e.slot = (int8_t)slot;
    e.fd = fd;
    e.transport = mkws_transport(mkw_sock_netif(fd));
    post_lossless(e);
    return ESP_OK;
  }

  httpd_ws_frame_t f;
  memset(&f, 0, sizeof f);
  if (httpd_ws_recv_frame(req, &f, 0) != ESP_OK) return ESP_FAIL;
  int slot = mkws_slot_of(&admit, fd);
  int kind = mkws_classify(slot, (uint8_t)f.type, f.final, f.len);
  if (kind == MKWS_TOO_BIG) return ESP_FAIL;  // the server closes the socket
  if (f.len > 0) {
    // The buffer's size, never the frame's: ESP-IDF refuses a longer frame.
    f.payload = rx_buf;
    if (httpd_ws_recv_frame(req, &f, sizeof rx_buf) != ESP_OK) return ESP_FAIL;
  }
  switch (kind) {
    case MKWS_DELIVER: {
      event e;
      e.kind = EV_FRAME;
      e.slot = (int8_t)slot;
      e.fd = fd;
      e.transport = 0;
      e.len = (uint8_t)f.len;
      memcpy(e.data, rx_buf, f.len);
      post_frame(e);
      break;
    }
    case MKWS_PING: {
      httpd_ws_frame_t pong;
      memset(&pong, 0, sizeof pong);
      pong.type = HTTPD_WS_TYPE_PONG;
      pong.payload = f.len > 0 ? rx_buf : NULL;
      pong.len = f.len;
      httpd_ws_send_frame(req, &pong);
      break;
    }
    case MKWS_PONG:
      pong_seen[slot] = true;
      break;
    case MKWS_CLOSE: {
      httpd_ws_frame_t c;
      memset(&c, 0, sizeof c);
      c.type = HTTPD_WS_TYPE_CLOSE;
      httpd_ws_send_frame(req, &c);
      httpd_sess_trigger_close(req->handle, fd);
      break;
    }
    default:  // MKWS_DROP
      break;
  }
  return ESP_OK;
}

// Every session, page fetches included. With close_fn set, the server leaves
// closing the socket to it.
static void on_close(httpd_handle_t, int fd) {
  int slot = mkws_release(&admit, fd);
  if (slot >= 0 && !stopping) {
    event e;
    memset(&e, 0, sizeof e);
    e.kind = EV_CLOSE;
    e.slot = (int8_t)slot;
    e.fd = fd;
    post_lossless(e);
  }
  close(fd);
}

static esp_err_t send_page(httpd_req_t *req, const char *type, const uint8_t *gz, size_t len) {
  httpd_resp_set_hdr(req, "Connection", "close");
  const char *match = NULL;
  char inm[sizeof etag + 8];
  if (httpd_req_get_hdr_value_str(req, "If-None-Match", inm, sizeof inm) == ESP_OK) match = inm;
  httpd_resp_set_hdr(req, "ETag", etag);
  httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
  esp_err_t r;
  if (match != NULL && strcmp(match, etag) == 0) {
    httpd_resp_set_status(req, "304 Not Modified");
    r = httpd_resp_send(req, NULL, 0);
  } else {
    if (req->method == HTTP_HEAD) {
      // The GET headers and its Content-Length, no body. httpd_resp_send
      // would send a length of 0 for an empty body.
      char head[192];
      int n = snprintf(head, sizeof head,
                       "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %u\r\nContent-Encoding: gzip\r\n"
                       "Connection: close\r\nETag: %s\r\nCache-Control: no-cache\r\n\r\n",
                       type, (unsigned)len, etag);
      r = (n > 0 && n < (int)sizeof head && httpd_send(req, head, n) >= 0) ? ESP_OK : ESP_FAIL;
    } else {
      httpd_resp_set_type(req, type);
      httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
      r = httpd_resp_send(req, (const char *)gz, len);
    }
  }
  httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));  // free the socket at once
  return r;
}

static esp_err_t on_index(httpd_req_t *req) {
  return send_page(req, "text/html; charset=utf-8", MKWEB_INDEX_GZ, MKWEB_INDEX_GZ_LEN);
}

// ---- Loop task ----

static void do_work(void *arg) {
  work *w = (work *)arg;
  if (httpd_ws_get_fd_info(server, w->fd) == HTTPD_WS_CLIENT_WEBSOCKET) {
    httpd_ws_frame_t f;
    memset(&f, 0, sizeof f);
    f.type = (httpd_ws_type_t)w->type;
    f.payload = w->len > 0 ? w->data : NULL;
    f.len = w->len;
    httpd_ws_send_frame_async(server, w->fd, &f);
    if (w->close_after) httpd_sess_trigger_close(server, w->fd);
  }
  free(w);
}

static bool queue_send(int fd, uint8_t type, const uint8_t *p, size_t len, bool close_after) {
  if (server == NULL || len > MKWS_FRAME_MAX) return false;
  work *w = (work *)malloc(sizeof *w);
  if (w == NULL) return false;
  w->fd = fd;
  w->type = type;
  w->close_after = close_after;
  w->len = (uint16_t)len;
  if (len > 0) memcpy(w->data, p, len);
  if (httpd_queue_work(server, do_work, w) != ESP_OK) {
    free(w);
    return false;
  }
  return true;
}

static void end_all() {
  for (int i = 0; i < MKWS_MAX; i++) {
    uint8_t transport;
    if (mkws_close(&table, i, &transport) && core_ops != NULL) core_ops->end(transport, (uint8_t)i);
  }
}

static void start() {
  if (etag[0] == 0) {
    const esp_app_desc_t *d = esp_ota_get_app_description();
    int n = snprintf(etag, sizeof etag, "\"");
    for (int i = 0; i < 8; i++) n += snprintf(etag + n, sizeof etag - n, "%02x", d->app_elf_sha256[i]);
    snprintf(etag + n, sizeof etag - n, "\"");
  }
  mkws_admit_init(&admit);
  mkws_table_init(&table);
  xQueueReset(events);
  for (int i = 0; i < MKWS_MAX; i++) pong_seen[i] = false;
  stopping = false;
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.server_port = 80;
  c.max_open_sockets = 7;  // 2 WebSockets and 5 fetches, within LWIP_MAX_SOCKETS less httpd's 3
  c.lru_purge_enable = false;  // a burst of fetches never closes a WebSocket
  c.max_uri_handlers = 4;  // / GET, / HEAD, /mk
  c.open_fn = on_open;
  c.close_fn = on_close;
  if (httpd_start(&server, &c) != ESP_OK) {
    server = NULL;
    Serial.println("meshkeep: web server did not start");
    return;
  }
  httpd_uri_t index = {};
  index.uri = "/";
  index.method = HTTP_GET;
  index.handler = on_index;
  httpd_register_uri_handler(server, &index);
  index.method = HTTP_HEAD;  // same handler, headers only
  httpd_register_uri_handler(server, &index);
  httpd_uri_t ws = {};
  ws.uri = "/mk";
  ws.method = HTTP_GET;
  ws.handler = on_ws;
  ws.is_websocket = true;
  ws.handle_ws_control_frames = true;  // pongs count as answers
  httpd_register_uri_handler(server, &ws);
}

static void stop() {
  stopping = true;
  httpd_stop(server);
  server = NULL;
  end_all();
}

void mkweb_begin(const mkweb_core *core) {
  core_ops = core;
  events = xQueueCreate(QUEUE_LEN, sizeof(event));
  mkws_table_init(&table);
}

static uint64_t loop_now;

// One event from the queue into the core. False when the queue is empty.
static bool take_event(void *) {
  event e;
  if (xQueueReceive(events, &e, 0) != pdTRUE) return false;
  if (server == NULL) return true;  // from before a stop
  uint8_t transport;
  switch (e.kind) {
    case EV_OPEN:
      if (mkws_open(&table, e.slot, e.fd, e.transport, loop_now, &transport) && core_ops != NULL) {
        core_ops->end(transport, (uint8_t)e.slot);  // a stale session never passes on
      }
      break;
    case EV_FRAME:
      if (mkws_heard(&table, e.slot, loop_now) && core_ops != NULL) {
        core_ops->rx(table.s[e.slot].transport, (uint8_t)e.slot, e.data, e.len);
      }
      break;
    case EV_CLOSE:
      if (mkws_close(&table, e.slot, &transport) && core_ops != NULL) core_ops->end(transport, (uint8_t)e.slot);
      break;
  }
  return true;
}

void mkweb_loop() {
  if (events == NULL) return;
  bool want = mkw_ap_on();
  if (want && server == NULL) start();
  if (!want && server != NULL) stop();

  uint64_t now = now_ms();
  loop_now = now;
  mkws_drain(take_event, NULL);  // at most MKWS_EVENTS_PER_PASS: the radio keeps its turn

  for (int i = 0; i < MKWS_MAX; i++) {
    if (pong_seen[i]) {
      pong_seen[i] = false;
      mkws_heard(&table, i, now);
    }
  }

  if (server != NULL) {
    int slot;
    bool retry[MKWS_MAX] = {};
    for (int act = mkws_due(&table, now, &slot); act != MKWS_ACT_NONE; act = mkws_due(&table, now, &slot)) {
      int fd = table.s[slot].fd;
      if (act == MKWS_ACT_PING) {
        queue_send(fd, HTTPD_WS_TYPE_PING, NULL, 0, false);
      } else {
        const uint8_t code[2] = {MKWS_CLOSE_GONE >> 8, MKWS_CLOSE_GONE & 0xff};
        if (!queue_send(fd, HTTPD_WS_TYPE_CLOSE, code, sizeof code, true)) retry[slot] = true;
      }
    }
    for (int i = 0; i < MKWS_MAX; i++) {
      if (retry[i]) mkws_close_failed(&table, i);  // tried again next pass
    }
  }

  unsigned n = mkws_count(&table);
  if (n != reported) {
    reported = n;
    mkw_set_websockets(n);
  }
}

bool mkweb_send(uint8_t transport, uint8_t client, const uint8_t *frame, size_t len) {
  int fd = mkws_route(&table, transport, client);
  return fd >= 0 && queue_send(fd, HTTPD_WS_TYPE_BINARY, frame, len, false);
}

#endif  // ESP32

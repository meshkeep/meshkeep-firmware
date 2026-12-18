/* The depot's embedded page files over HTTP (meshkeep-spec web-interface.md,
 * HTTP). No ESP-IDF or Arduino code; host-tested by meshkeep/test/page_test.cpp. */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* URL path, Content-Type and gzipped bytes of one embedded asset. */
struct mkpage_asset {
  const char *path;
  const char *type;
  const uint8_t *gz;
  size_t len;
};

/* One registered handler: an asset for GET or HEAD. */
struct mkpage_route {
  const char *path;
  bool head;
  const struct mkpage_asset *asset;
};

/* 256 bytes covers the longest head: status, the longest Content-Type,
 * lengths and ETag. */
#define MKPAGE_HEAD_MAX 256

/* A prepared response. GET and HEAD share `head`; GET alone sends `body`. */
struct mkpage_response {
  char head[MKPAGE_HEAD_MAX];
  size_t head_len;
  const uint8_t *body;
  size_t body_len;
};

/* Every asset gets GET and then HEAD, two routes per asset. Returns the total
 * (which may exceed `cap`); writes at most `cap` routes. */
size_t mkpage_routes(const struct mkpage_asset *assets, size_t n, struct mkpage_route *out, size_t cap);

/* Prepares the reply for `asset`. When `inm` (the If-None-Match request
 * header value, or NULL) equals `etag`, the reply is 304 Not Modified with no
 * body. Otherwise the 200 head is identical for GET and HEAD, with the body
 * only for GET. False if the head does not fit. */
bool mkpage_respond(const struct mkpage_asset *asset, bool head, const char *inm, const char *etag,
                    struct mkpage_response *out);

/* The 204 No Content head for /favicon.ico, or 0 if it does not fit. */
size_t mkpage_head_204(char *buf, size_t cap);

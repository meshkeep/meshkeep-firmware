#include "page.h"

#include <stdio.h>
#include <string.h>

static bool fits(int n, size_t cap) {
  return n > 0 && (size_t)n < cap;
}

size_t mkpage_routes(const struct mkpage_asset *assets, size_t n, struct mkpage_route *out, size_t cap) {
  size_t k = 0;
  for (size_t i = 0; i < n; i++) {
    for (int head = 0; head < 2; head++) {
      if (k < cap) {
        out[k].path = assets[i].path;
        out[k].head = head != 0;
        out[k].asset = &assets[i];
      }
      k++;
    }
  }
  return k;
}

static size_t head_200(char *buf, size_t cap, const char *type, size_t len, const char *etag) {
  int n = snprintf(buf, cap,
                   "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %u\r\nContent-Encoding: gzip\r\n"
                   "Connection: close\r\nETag: %s\r\nCache-Control: no-cache\r\n\r\n",
                   type, (unsigned)len, etag);
  return fits(n, cap) ? (size_t)n : 0;
}

static size_t head_304(char *buf, size_t cap, const char *etag) {
  int n = snprintf(buf, cap,
                   "HTTP/1.1 304 Not Modified\r\nConnection: close\r\nETag: %s\r\nCache-Control: no-cache\r\n\r\n",
                   etag);
  return fits(n, cap) ? (size_t)n : 0;
}

bool mkpage_respond(const struct mkpage_asset *asset, bool head, const char *inm, const char *etag,
                    struct mkpage_response *out) {
  memset(out, 0, sizeof *out);
  if (inm != NULL && strcmp(inm, etag) == 0) {
    out->head_len = head_304(out->head, sizeof out->head, etag);
    return out->head_len > 0;
  }
  out->head_len = head_200(out->head, sizeof out->head, asset->type, asset->len, etag);
  if (out->head_len == 0) return false;
  if (!head) {
    out->body = asset->gz;
    out->body_len = asset->len;
  }
  return true;
}

size_t mkpage_head_204(char *buf, size_t cap) {
  int n = snprintf(buf, cap, "HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n");
  return fits(n, cap) ? (size_t)n : 0;
}

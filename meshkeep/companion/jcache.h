// Read cache for the companion's journal files (spec #343). The core reads
// the journal a few bytes at a time (record header, 64-byte body chunks,
// CRC), and each platform read opened, seeked and closed the file. On SPIFFS
// and LittleFS a journal built from many small appends makes that slow
// enough that starting the core took over a minute with a 30 KB journal, so
// the companion missed what it was meant to hear after a reset. Small reads
// are served from one cached window of a file; a miss refills the window
// with one platform read. Plain C++11, no Arduino.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct mk_jcache {
  uint8_t *buf;
  uint32_t cap;
  int file;  // -1 when empty
  uint32_t off;
  uint32_t len;
};

// Reads `want` bytes of `file` at `off` into `buf`; true when all were read.
typedef bool (*mk_jcache_fill_fn)(void *ctx, uint8_t file, uint32_t off, uint8_t *buf, uint32_t want);
// The file's length, or -1 when it cannot be read.
typedef int32_t (*mk_jcache_size_fn)(void *ctx, uint8_t file);

static inline void mk_jcache_init(mk_jcache *c, uint8_t *buf, uint32_t cap) {
  c->buf = buf;
  c->cap = cap;
  c->file = -1;
  c->off = 0;
  c->len = 0;
}

// Forget the window when `file` is appended to or reset.
static inline void mk_jcache_drop(mk_jcache *c, uint8_t file) {
  if (c->file == (int)file) c->file = -1;
}

// Copies `len` bytes of `file` at `off` into `out`. Returns 0, or -1 when
// the file is shorter or a platform read fails (the window is then empty).
static inline int32_t mk_jcache_read(mk_jcache *c, uint8_t file, uint32_t off, uint8_t *out, size_t len,
                                     mk_jcache_size_fn size, mk_jcache_fill_fn fill, void *ctx) {
  while (len > 0) {
    if (c->file == (int)file && off >= c->off && off < c->off + c->len) {
      uint32_t at = off - c->off;
      uint32_t n = c->len - at;
      if (n > len) n = (uint32_t)len;
      memcpy(out, c->buf + at, n);
      out += n;
      off += n;
      len -= n;
      continue;
    }
    c->file = -1;
    int32_t flen = size(ctx, file);
    if (flen < 0 || off >= (uint32_t)flen) return -1;
    uint32_t want = (uint32_t)flen - off;
    if (want > c->cap) want = c->cap;
    if (!fill(ctx, file, off, c->buf, want)) return -1;
    c->file = file;
    c->off = off;
    c->len = want;
  }
  return 0;
}

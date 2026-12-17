#include <stdio.h>
#include "glue.h"

#include <string.h>

/* ---- Serial frames ---- */

enum { ST_LINE = 0, ST_LEN0, ST_LEN1, ST_BODY, ST_SKIP };

void mk_frame_reset(struct mk_frame_reader *r) {
  r->state = ST_LINE;
  r->want = 0;
  r->got = 0;
  r->started_ms = 0;
  r->len = 0;
}

int mk_frame_busy(const struct mk_frame_reader *r) {
  return r->state != ST_LINE;
}

int mk_frame_expire(struct mk_frame_reader *r, uint32_t now_ms) {
  if (r->state == ST_LINE) return 0;
  if ((uint32_t)(now_ms - r->started_ms) < MK_FRAME_TIMEOUT_MS) return 0;
  mk_frame_reset(r);
  return 1;
}

int mk_frame_byte(struct mk_frame_reader *r, uint8_t c, uint32_t now_ms, int line_empty) {
  mk_frame_expire(r, now_ms);
  switch (r->state) {
    case ST_LINE:
      if (c == '<' && line_empty) {
        r->state = ST_LEN0;
        r->started_ms = now_ms;
        return MK_FR_NONE;
      }
      return MK_FR_CLI;
    case ST_LEN0:
      r->want = c;
      r->state = ST_LEN1;
      return MK_FR_NONE;
    case ST_LEN1:
      r->want |= (uint16_t)c << 8;
      r->got = 0;
      if (r->want == 0) {
        mk_frame_reset(r);
      } else {
        r->state = r->want > MK_PROTO_FRAME_MAX ? ST_SKIP : ST_BODY;
      }
      return MK_FR_NONE;
    case ST_BODY:
      r->frame[r->got++] = c;
      if (r->got == r->want) {
        r->len = r->got;
        r->state = ST_LINE;
        return MK_FR_FRAME;
      }
      return MK_FR_NONE;
    default: /* ST_SKIP */
      if (++r->got == r->want) mk_frame_reset(r);
      return MK_FR_NONE;
  }
}

/* ---- Record files ---- */

static const char HEX[] = "0123456789abcdef";

static void hex(char *out, const uint8_t *p, size_t n) {
  for (size_t i = 0; i < n; i++) {
    out[2 * i] = HEX[p[i] >> 4];
    out[2 * i + 1] = HEX[p[i] & 15];
  }
}

void mk_rec_name(const uint8_t key[MK_KEY_LEN], char slot, char out[MK_REC_NAME_LEN + 1]) {
  uint32_t h = 2166136261UL;
  for (int i = 5; i < MK_KEY_LEN; i++) h = (h ^ key[i]) * 16777619UL;
  uint8_t hb[4] = {(uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h};
  hex(out, key, 5);  /* class and id bytes 0 to 3 */
  hex(out + 10, hb, 4);
  out[18] = slot;
  out[19] = 0;
}

static int hexval(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

int mk_rec_name_class(const char *name) {
  if (strlen(name) != MK_REC_NAME_LEN) return -1;
  for (int i = 0; i < 18; i++) {
    if (hexval(name[i]) < 0) return -1;
  }
  if (name[18] != 'a' && name[18] != 'b') return -1;
  return hexval(name[0]) << 4 | hexval(name[1]);
}

uint32_t mk_crc32(const uint8_t *p, size_t n) {
  uint32_t c = 0xFFFFFFFFUL;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320UL & (0 - (c & 1)));
  }
  return ~c;
}

static void put32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

size_t mk_rec_encode(uint32_t seq, const uint8_t key[MK_KEY_LEN], const uint8_t *value, size_t len,
                     uint8_t *out, size_t cap) {
  size_t n = MK_REC_OVERHEAD + len;
  if (n > cap || len > 0xFFFF) return 0;
  memcpy(out, "MKR1", 4);
  put32(out + 4, seq);
  memcpy(out + 8, key, MK_KEY_LEN);
  out[8 + MK_KEY_LEN] = (uint8_t)len;
  out[9 + MK_KEY_LEN] = (uint8_t)(len >> 8);
  if (len > 0) memcpy(out + 10 + MK_KEY_LEN, value, len);
  put32(out + n - 4, mk_crc32(out, n - 4));
  return n;
}

int mk_rec_decode(const uint8_t *buf, size_t n, uint32_t *seq, uint8_t key[MK_KEY_LEN],
                  const uint8_t **value, size_t *len) {
  if (n < MK_REC_OVERHEAD || memcmp(buf, "MKR1", 4) != 0) return 0;
  size_t l = (size_t)buf[8 + MK_KEY_LEN] | (size_t)buf[9 + MK_KEY_LEN] << 8;
  if (n != MK_REC_OVERHEAD + l) return 0;
  if (get32(buf + n - 4) != mk_crc32(buf, n - 4)) return 0;
  *seq = get32(buf + 4);
  memcpy(key, buf + 8, MK_KEY_LEN);
  *value = buf + 10 + MK_KEY_LEN;
  *len = l;
  return 1;
}

/* ---- Store size ---- */

static uint32_t pad(uint32_t n, uint32_t prog) {
  return (n + prog - 1) / prog * prog;
}

uint32_t mk_blocks_within(uint32_t block_size, uint32_t prog_size, uint32_t block_count, size_t heap_budget) {
  /* Mirrors meshkeep-core: header 20, successor mark slot 16, smallest
   * record 27 bytes, each padded to the program unit. */
  if (prog_size == 0 || block_size <= pad(16, prog_size) + pad(20, prog_size)) return 0;
  uint64_t per_seg = (block_size - pad(16, prog_size) - pad(20, prog_size)) / pad(27, prog_size);
  uint64_t per_block = per_seg * 4 + 64;
  uint64_t limit = (uint64_t)(heap_budget / 4) * 2; /* the core's log cap, a quarter, times two */
  uint64_t n = limit / per_block;
  return n < block_count ? (uint32_t)n : block_count;
}

/* ---- Free heap figures ---- */

void mk_heap_init(mk_heap *h) {
  h->free_now = 0;
  h->largest = 0;
  h->min_free = (size_t)-1;
  h->start_free = (size_t)-1;
}

void mk_heap_note(mk_heap *h, size_t free_now, size_t largest) {
  h->free_now = free_now;
  h->largest = largest;
  if (free_now < h->min_free) h->min_free = free_now;
}

int mk_heap_start(const mk_heap *h, char *buf, size_t cap) {
  if (h->start_free == (size_t)-1) return snprintf(buf, cap, "not checked");
  return snprintf(buf, cap, "%lu", (unsigned long)h->start_free);
}

int mk_heap_format(const mk_heap *h, char *buf, size_t cap) {
  char start[24];
  mk_heap_start(h, start, sizeof start);
  size_t min_free = h->min_free < h->free_now ? h->min_free : h->free_now;
  return snprintf(buf, cap, "heap free %lu, largest %lu, min %lu, at start %s", (unsigned long)h->free_now,
                  (unsigned long)h->largest, (unsigned long)min_free, start);
}

/* ---- Transmit priorities ---- */

uint8_t mk_tx_priority(uint8_t tx_class) {
  return (uint8_t)(MK_TX_PRIORITY_BASE + (tx_class <= MK_TX_MEMBER ? tx_class : MK_TX_MEMBER));
}

/* ---- Ceiling copies ---- */

void mk_ceil_key(uint8_t key[MK_KEY_LEN]) {
  memset(key, 0, MK_KEY_LEN);
  key[0] = MK_CEIL_CLASS;
}

size_t mk_ceil_encode(const struct mk_ceil *c, uint8_t *out, size_t cap) {
  size_t n = 5 + (size_t)c->n * 7;
  if (c->n > MK_CEIL_MAX || n > cap) return 0;
  put32(out, c->time);
  out[4] = c->n;
  for (int i = 0; i < c->n; i++) {
    uint8_t *p = out + 5 + i * 7;
    p[0] = c->e[i].slot;
    p[1] = (uint8_t)c->e[i].epoch;
    p[2] = (uint8_t)(c->e[i].epoch >> 8);
    put32(p + 3, c->e[i].send);
  }
  return n;
}

int mk_ceil_decode(const uint8_t *v, size_t len, struct mk_ceil *c) {
  if (len < 5 || v[4] > MK_CEIL_MAX || len != 5 + (size_t)v[4] * 7) return 0;
  c->time = get32(v);
  c->n = v[4];
  for (int i = 0; i < c->n; i++) {
    const uint8_t *p = v + 5 + i * 7;
    c->e[i].slot = p[0];
    c->e[i].epoch = (uint16_t)(p[1] | p[2] << 8);
    c->e[i].send = get32(p + 3);
  }
  return 1;
}

uint32_t mk_ceil_send(const struct mk_ceil *c, uint8_t slot, uint16_t epoch) {
  for (int i = 0; i < c->n; i++) {
    if (c->e[i].slot == slot) return c->e[i].epoch == epoch ? c->e[i].send : 0;
  }
  return 0;
}

int mk_ceil_raise(struct mk_ceil *c, uint32_t time_s, int has_send, uint8_t slot, uint16_t epoch, uint32_t send) {
  int changed = 0;
  if (time_s > c->time) {
    c->time = time_s;
    changed = 1;
  }
  if (!has_send) return changed;
  for (int i = 0; i < c->n; i++) {
    if (c->e[i].slot != slot) continue;
    if (c->e[i].epoch != epoch) {
      c->e[i].epoch = epoch;
      c->e[i].send = send;
      return 1;
    }
    if (send > c->e[i].send) {
      c->e[i].send = send;
      return 1;
    }
    return changed;
  }
  if (c->n >= MK_CEIL_MAX) return -1;
  c->e[c->n].slot = slot;
  c->e[c->n].epoch = epoch;
  c->e[c->n].send = send;
  c->n++;
  return 1;
}

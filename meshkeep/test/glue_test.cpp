// Host test of meshkeep/depot/glue.cpp. Times are given, never read.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "glue.h"

static int failures;
#define CHECK(c)                                                    \
  do {                                                              \
    if (!(c)) {                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);           \
      failures++;                                                   \
    }                                                               \
  } while (0)

static int feed(mk_frame_reader *r, const uint8_t *p, size_t n, uint32_t t, int line_empty, int *cli) {
  int last = MK_FR_NONE;
  for (size_t i = 0; i < n; i++) {
    int e = mk_frame_byte(r, p[i], t, line_empty);
    if (e == MK_FR_CLI) (*cli)++;
    if (e != MK_FR_NONE) last = e;
  }
  return last;
}

static void test_frames() {
  mk_frame_reader r;
  mk_frame_reset(&r);
  int cli = 0;
  const uint8_t f[] = {'<', 3, 0, 0xD0, 0x01, 0x07};
  CHECK(feed(&r, f, sizeof f, 100, 1, &cli) == MK_FR_FRAME);
  CHECK(cli == 0 && r.len == 3 && r.frame[0] == 0xD0 && r.frame[2] == 0x07);
  CHECK(!mk_frame_busy(&r));

  // '<' in the middle of a CLI line is CLI input.
  CHECK(mk_frame_byte(&r, '<', 200, 0) == MK_FR_CLI);

  // A frame not finished within 1 s is dropped; the next byte is CLI input.
  const uint8_t part[] = {'<', 5, 0, 1, 2};
  cli = 0;
  CHECK(feed(&r, part, sizeof part, 1000, 1, &cli) == MK_FR_NONE);
  CHECK(mk_frame_busy(&r));
  CHECK(mk_frame_expire(&r, 1999) == 0);
  CHECK(mk_frame_expire(&r, 2000) == 1);
  CHECK(mk_frame_byte(&r, 'v', 2001, 1) == MK_FR_CLI);

  // Expiry also happens inside mk_frame_byte.
  cli = 0;
  feed(&r, part, sizeof part, 3000, 1, &cli);
  CHECK(mk_frame_byte(&r, 'x', 4000, 1) == MK_FR_CLI);

  // Too long: read and dropped, no frame.
  mk_frame_reset(&r);
  uint8_t big[3 + 200];
  big[0] = '<';
  big[1] = 200;
  big[2] = 0;
  memset(big + 3, 0x55, 200);
  cli = 0;
  CHECK(feed(&r, big, sizeof big, 5000, 1, &cli) == MK_FR_NONE);
  CHECK(cli == 0 && !mk_frame_busy(&r));

  // Zero length: nothing, back to the line.
  const uint8_t z[] = {'<', 0, 0};
  cli = 0;
  CHECK(feed(&r, z, sizeof z, 6000, 1, &cli) == MK_FR_NONE && !mk_frame_busy(&r));

  // Largest frame.
  uint8_t max[3 + MK_PROTO_FRAME_MAX];
  max[0] = '<';
  max[1] = MK_PROTO_FRAME_MAX;
  max[2] = 0;
  for (int i = 0; i < MK_PROTO_FRAME_MAX; i++) max[3 + i] = (uint8_t)i;
  cli = 0;
  CHECK(feed(&r, max, sizeof max, 7000, 1, &cli) == MK_FR_FRAME && r.len == MK_PROTO_FRAME_MAX);
  CHECK(r.frame[MK_PROTO_FRAME_MAX - 1] == MK_PROTO_FRAME_MAX - 1);
}

static void test_records() {
  uint8_t key[MK_KEY_LEN] = {7, 0xDE, 0xAD, 0xBE, 0xEF};
  char a[MK_REC_NAME_LEN + 1], b[MK_REC_NAME_LEN + 1];
  mk_rec_name(key, 'a', a);
  mk_rec_name(key, 'b', b);
  CHECK(strlen(a) == MK_REC_NAME_LEN);
  CHECK(strncmp(a, "07deadbeef", 10) == 0);
  CHECK(strncmp(a, b, 18) == 0 && a[18] == 'a' && b[18] == 'b');
  CHECK(mk_rec_name_class(a) == 7);
  CHECK(mk_rec_name_class("07deadbeef00000000c") == -1);
  CHECK(mk_rec_name_class("prefs") == -1);
  // SPIFFS: names up to 31 characters with the directory.
  CHECK(strlen(MK_REC_DIR) + 1 + MK_REC_NAME_LEN <= 31);

  uint8_t key2[MK_KEY_LEN];
  memcpy(key2, key, sizeof key);
  key2[16] = 1;
  char a2[MK_REC_NAME_LEN + 1];
  mk_rec_name(key2, 'a', a2);
  CHECK(strcmp(a, a2) != 0);

  uint8_t val[300];
  for (int i = 0; i < 300; i++) val[i] = (uint8_t)(i * 7);
  uint8_t file[400];
  size_t n = mk_rec_encode(42, key, val, sizeof val, file, sizeof file);
  CHECK(n == MK_REC_OVERHEAD + 300);
  uint32_t seq = 0;
  uint8_t k[MK_KEY_LEN];
  const uint8_t *v = NULL;
  size_t len = 0;
  CHECK(mk_rec_decode(file, n, &seq, k, &v, &len) == 1);
  CHECK(seq == 42 && len == 300 && memcmp(k, key, MK_KEY_LEN) == 0 && memcmp(v, val, 300) == 0);
  // Torn: short file, or a flipped byte.
  CHECK(mk_rec_decode(file, n - 1, &seq, k, &v, &len) == 0);
  file[50] ^= 1;
  CHECK(mk_rec_decode(file, n, &seq, k, &v, &len) == 0);
  CHECK(mk_rec_encode(1, key, val, 300, file, 300) == 0);
  // The zlib check value.
  CHECK(mk_crc32((const uint8_t *)"123456789", 9) == 0xCBF43926UL);
}

static void test_budget() {
  // 4 KB flash blocks: 145 minimum records a segment, 644 bytes each.
  CHECK(mk_blocks_within(4096, 4, 768, 0) == 0);
  CHECK(mk_blocks_within(4096, 4, 768, 4 * 644 * 10 / 2) == 10);
  CHECK(mk_blocks_within(4096, 4, 768, 1024 * 1024) == 768);  // whole 3 MB within 1 MB
  CHECK(mk_blocks_within(4096, 4, 768, 128 * 1024) == 101);
  // 64 KB card blocks, 512-byte sectors: 126 a segment, 568 bytes each.
  CHECK(mk_blocks_within(65536, 512, 256, 384 * 1024) == 256);
  CHECK(mk_blocks_within(65536, 512, 256, 4 * 568 * 100 / 2) == 100);
  // The fixed per-board figures in meshkeep/platformio.ini fit their budgets.
  CHECK(mk_blocks_within(4096, 4, 768, 131072) >= 96);     // Heltec V3
  CHECK(mk_blocks_within(4096, 4, 768, 1048576) >= 768);   // Heltec V4
  CHECK(mk_blocks_within(65536, 512, 256, 393216) >= 256); // LilyGo T3-S3
  CHECK(mk_blocks_within(4096, 4, 512, 114688) >= 80);     // RAK4631, 2 MB chip
}

static void test_priorities() {
  CHECK(mk_tx_priority(MK_TX_STATUS_OR_CHECK) < mk_tx_priority(MK_TX_ANNOUNCE));
  CHECK(mk_tx_priority(MK_TX_ANNOUNCE) < mk_tx_priority(MK_TX_REPLAY));
  CHECK(mk_tx_priority(MK_TX_REPLAY) < mk_tx_priority(MK_TX_PUSH_SYMBOL));
  CHECK(mk_tx_priority(MK_TX_STATUS_OR_CHECK) > 63);  // after any forwarded flood (hop count)
  CHECK(mk_tx_priority(MK_TX_MEMBER) < 0xFF);         // the queue's search starts at 0xFF
}

static void test_ceilings() {
  mk_ceil c;
  memset(&c, 0, sizeof c);
  uint8_t buf[MK_CEIL_VALUE_MAX];
  CHECK(mk_ceil_raise(&c, 100, 1, 3, 7, 500) == 1);
  CHECK(mk_ceil_raise(&c, 50, 1, 3, 7, 400) == 0);  // raise only
  CHECK(mk_ceil_send(&c, 3, 7) == 500 && c.time == 100);
  CHECK(mk_ceil_raise(&c, 100, 1, 3, 7, 756) == 1);
  CHECK(mk_ceil_raise(&c, 200, 0, 0, 0, 0) == 1);
  CHECK(c.time == 200 && c.n == 1);
  CHECK(mk_ceil_send(&c, 3, 8) == 0);  // other epoch
  CHECK(mk_ceil_send(&c, 4, 7) == 0);  // other slot
  // A new epoch overwrites the slot's entry, even with a lower ceiling.
  CHECK(mk_ceil_raise(&c, 200, 1, 3, 8, 10) == 1);
  CHECK(c.n == 1 && mk_ceil_send(&c, 3, 8) == 10 && mk_ceil_send(&c, 3, 7) == 0);
  CHECK(mk_ceil_raise(&c, 200, 1, 9, 0x1234, 77) == 1);
  size_t n = mk_ceil_encode(&c, buf, sizeof buf);
  CHECK(n == 5 + 2 * 7);
  mk_ceil d;
  CHECK(mk_ceil_decode(buf, n, &d));
  CHECK(d.time == 200 && d.n == 2 && mk_ceil_send(&d, 3, 8) == 10 && mk_ceil_send(&d, 9, 0x1234) == 77);
  CHECK(!mk_ceil_decode(buf, n - 1, &d));
  CHECK(!mk_ceil_decode(buf, 3, &d));
  CHECK(mk_ceil_encode(&c, buf, n - 1) == 0);
  // The record stays bounded however many epochs pass.
  for (uint16_t e = 0; e < 1000; e++) CHECK(mk_ceil_raise(&c, 0, 1, 3, e, e + 1) >= 0);
  CHECK(c.n == 2);
  for (int s = 0; s < 40; s++) mk_ceil_raise(&c, 0, 1, (uint8_t)s, 1, 1);
  CHECK(c.n == MK_CEIL_MAX);
  CHECK(mk_ceil_raise(&c, 0, 1, 200, 1, 1) == -1);
  CHECK(mk_ceil_encode(&c, buf, sizeof buf) == MK_CEIL_VALUE_MAX);
}

static void test_heap() {
  mk_heap h;
  mk_heap_init(&h);
  char b[96];
  mk_heap_format(&h, b, sizeof b);
  CHECK(strstr(b, "at start not checked") != nullptr);
  h.start_free = 5000;
  mk_heap_note(&h, 4000, 3000);
  mk_heap_note(&h, 3500, 2000);
  mk_heap_note(&h, 3900, 2500);
  int n = mk_heap_format(&h, b, sizeof b);
  CHECK(strcmp(b, "heap free 3900, largest 2500, min 3500, at start 5000") == 0);
  CHECK(n == (int)strlen(b));
  // A platform minimum below every sample is kept; an unset one reads as the current figure.
  h.min_free = 100;
  mk_heap_format(&h, b, sizeof b);
  CHECK(strstr(b, "min 100,") != nullptr);
  mk_heap_init(&h);
  h.free_now = 7;
  mk_heap_format(&h, b, sizeof b);
  CHECK(strstr(b, "free 7,") != nullptr && strstr(b, "min 7,") != nullptr);
  // Truncates inside the buffer.
  char s[8];
  mk_heap_format(&h, s, sizeof s);
  CHECK(strlen(s) == 7);
}

int main() {
  test_frames();
  test_records();
  test_budget();
  test_priorities();
  test_ceilings();
  test_heap();
  if (failures) {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("glue tests passed\n");
  return 0;
}

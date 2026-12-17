/* Depot glue that needs no Arduino or radio: the serial frame reader, the
 * record file codec, the store size for a heap budget and the transmit
 * priorities. Host-tested by meshkeep/test/glue_test.cpp. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "meshkeep.h"

/* ---- Serial frames beside the repeater CLI (wire format section 8) ----
 * A '<' as the first byte of a line starts a frame: 2-byte little-endian
 * length, then the frame, without echo. A frame not complete within 1 s of
 * its '<' is discarded. A length of 0 or above MK_PROTO_FRAME_MAX is read
 * and dropped. Every other byte goes to the CLI. */

#define MK_FRAME_TIMEOUT_MS 1000

enum mk_frame_event {
  MK_FR_NONE = 0,  /* byte consumed, nothing to do */
  MK_FR_CLI = 1,   /* byte belongs to the CLI line */
  MK_FR_FRAME = 2, /* a frame is complete in `frame`, `len` bytes */
};

struct mk_frame_reader {
  uint8_t state;
  uint16_t want;
  uint16_t got;
  uint32_t started_ms;
  uint16_t len;
  uint8_t frame[MK_PROTO_FRAME_MAX];
};

void mk_frame_reset(struct mk_frame_reader *r);

/* One byte from the port. `line_empty`: the CLI line buffer holds nothing. */
int mk_frame_byte(struct mk_frame_reader *r, uint8_t c, uint32_t now_ms, int line_empty);

/* Drops a frame older than the timeout. Returns 1 if one was dropped. */
int mk_frame_expire(struct mk_frame_reader *r, uint32_t now_ms);

/* Whether a frame is being read (bytes then are not CLI input). */
int mk_frame_busy(const struct mk_frame_reader *r);

/* ---- Record files ----
 * Each keyed record is kept in one of two files, slots 'a' and 'b'. A write
 * goes to the slot not holding the current copy with the next sequence
 * number, and the old slot is removed after. At start the valid copy with
 * the higher sequence wins, so a power cut mid-write keeps the old record.
 *
 * File: "MKR1" (4), sequence (4), key (17), length (2), value, CRC-32 (4)
 * over everything before it. Integers little-endian. */

#define MK_REC_DIR "/mk"
#define MK_REC_OVERHEAD (4 + 4 + MK_KEY_LEN + 2 + 4)
#define MK_REC_NAME_LEN 19 /* without the directory and the NUL */

/* The file name for `key` in `slot` ('a' or 'b'): class (2 hex), id bytes
 * 0 to 3 (8 hex), FNV-1a of id bytes 4 to 15 (8 hex), slot. Unique for the
 * depot's classes 4 to 7, whose ids are a depot ID then zeros. */
void mk_rec_name(const uint8_t key[MK_KEY_LEN], char slot, char out[MK_REC_NAME_LEN + 1]);

/* The record class a file name holds, or -1 if it is not a record name. */
int mk_rec_name_class(const char *name);

/* Encodes into `out`; returns the length, or 0 if `cap` is too small. */
size_t mk_rec_encode(uint32_t seq, const uint8_t key[MK_KEY_LEN], const uint8_t *value, size_t len,
                     uint8_t *out, size_t cap);

/* Decodes a file. Returns 1 and points `value` into `buf`, or 0 if the file
 * is not a whole, valid record. */
int mk_rec_decode(const uint8_t *buf, size_t n, uint32_t *seq, uint8_t key[MK_KEY_LEN],
                  const uint8_t **value, size_t *len);

uint32_t mk_crc32(const uint8_t *p, size_t n);

/* ---- Store size within the heap budget ----
 * The core refuses a device whose worst-case RAM index (every segment full
 * of minimum-size records, 2 bytes each, doubled, plus 64 bytes per
 * segment) exceeds half its budget (meshkeep-core blockstore::index_bound).
 * The firmware presents only as many blocks as that allows. */
uint32_t mk_blocks_within(uint32_t block_size, uint32_t prog_size, uint32_t block_count, size_t heap_budget);

/* ---- Free heap figures ----
 * What `meshkeep status` and the boot line print. `min_free` starts at
 * SIZE_MAX and falls to the lowest figure noted. On ESP32 the platform keeps
 * its own minimum and it is passed through; on nRF52 the firmware notes the
 * free figure each loop pass, so the minimum is the lowest sample. */
typedef struct {
  size_t free_now;
  size_t largest;
  size_t min_free;
  size_t start_free; /* free heap the start check saw; SIZE_MAX if it never ran */
} mk_heap;

void mk_heap_init(mk_heap *h);
void mk_heap_note(mk_heap *h, size_t free_now, size_t largest);
/* "heap free 1234, largest 1000, min 900, at start 5000" ("not checked" if the
 * start check never ran). Returns the length
 * written (snprintf semantics, never past `cap`). */
/* "5000" or "not checked". */
int mk_heap_start(const mk_heap *h, char *buf, size_t cap);
int mk_heap_format(const mk_heap *h, char *buf, size_t cap);

/* ---- Transmit priorities ----
 * MeshCore's queue sends the lowest number first. Upstream queues routed
 * traffic at 0, the node's own packets at 0 to 5, and a forwarded flood at
 * its hop count (at most 63). Depot packets go at 0xF0 plus their class, so
 * they never pass anything upstream queues, and keep transmit order among
 * themselves (state-machines.md): statuses and lists, announcements,
 * replays and push batches, push symbols. */
#define MK_TX_PRIORITY_BASE 0xF0
uint8_t mk_tx_priority(uint8_t tx_class);

/* ---- Ceiling copies (microSD) ----
 * One firmware-private record holds the depot's keyed ceiling copies: the
 * time ceiling and one (slot, epoch, send ceiling) entry per slot. An entry
 * is overwritten when its slot's epoch changes, so the record never grows
 * past MK_CEIL_MAX entries. Value: time (4 LE), count (1), then per entry
 * slot (1), epoch (2 LE), send (4 LE). */

#define MK_CEIL_CLASS 0xC0
#define MK_CEIL_MAX 16
#define MK_CEIL_VALUE_MAX (5 + MK_CEIL_MAX * 7)

struct mk_ceil_entry {
  uint8_t slot;
  uint16_t epoch;
  uint32_t send;
};

struct mk_ceil {
  uint32_t time;
  uint8_t n;
  struct mk_ceil_entry e[MK_CEIL_MAX];
};

/* The record's key: MK_CEIL_CLASS then zeros. */
void mk_ceil_key(uint8_t key[MK_KEY_LEN]);

/* Returns the length, or 0 if `cap` is too small. */
size_t mk_ceil_encode(const struct mk_ceil *c, uint8_t *out, size_t cap);

/* Returns 1, or 0 if the value is not a whole, valid ceiling record. */
int mk_ceil_decode(const uint8_t *v, size_t len, struct mk_ceil *c);

/* The send ceiling for a slot and epoch; 0 if none or the epoch differs. */
uint32_t mk_ceil_send(const struct mk_ceil *c, uint8_t slot, uint16_t epoch);

/* Raises only: time to the larger, and, when `has_send`, the slot's send
 * ceiling to the larger within the same epoch or replaced by another epoch's.
 * Returns 1 if anything changed, 0 if not, -1 if the slot has no room. */
int mk_ceil_raise(struct mk_ceil *c, uint32_t time_s, int has_send, uint8_t slot, uint16_t epoch, uint32_t send);

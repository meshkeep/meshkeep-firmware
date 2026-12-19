// See records.h. The record table and two-slot files moved from depot.cpp.
#include "records.h"

#include <stdio.h>
#include <string.h>

#include "glue.h"
#include "platform.h"

static const mk_record_fs *fs;

// 4-byte aligned: on nRF52 the Wio's LittleFS reads of a 256-byte record or
// more go straight to nrfx_qspi_read, which refuses an unaligned buffer.
alignas(4) static uint8_t file_buf[MK_RECORD_MAX + MK_REC_OVERHEAD];
static_assert(alignof(file_buf) >= 4, "record reads need 4-byte alignment");

#ifdef MK_PLATFORM_HOST
size_t mk_records_buf_align() { return alignof(file_buf); }
#endif

static void rec_path(const uint8_t key[MK_KEY_LEN], char slot, char *out, size_t cap) {
  char name[MK_REC_NAME_LEN + 1];
  mk_rec_name(key, slot, name);
  snprintf(out, cap, "%s/%s", MK_REC_DIR, name);
}

// The current copy of each record: which slot, which sequence.
struct rec_entry {
  bool used;
  char slot;
  uint32_t seq;
  uint8_t key[MK_KEY_LEN];
};
static rec_entry recs[MESHKEEP_RECORDS_MAX];

static rec_entry *rec_find(const uint8_t key[MK_KEY_LEN], bool make) {
  rec_entry *free_slot = NULL;
  for (int i = 0; i < MESHKEEP_RECORDS_MAX; i++) {
    if (recs[i].used && memcmp(recs[i].key, key, MK_KEY_LEN) == 0) return &recs[i];
    if (!recs[i].used && free_slot == NULL) free_slot = &recs[i];
  }
  if (!make || free_slot == NULL) return NULL;
  memset(free_slot, 0, sizeof *free_slot);
  memcpy(free_slot->key, key, MK_KEY_LEN);
  return free_slot;
}

bool mk_records_begin(const mk_record_fs *f) {
  fs = f;
  memset(recs, 0, sizeof recs);
  return fs->begin(fs->ctx);
}

// Writes or (empty value) deletes one record. True once durable.
bool mk_records_put(const uint8_t key[MK_KEY_LEN], const uint8_t *value, size_t len) {
  char path[48];
  rec_entry *e = rec_find(key, len > 0);
  if (len == 0) {
    rec_path(key, 'a', path, sizeof path);
    bool ok = fs->remove(fs->ctx, path);
    rec_path(key, 'b', path, sizeof path);
    ok = fs->remove(fs->ctx, path) && ok;
    if (ok && e != NULL) e->used = false;
    return ok;
  }
  if (e == NULL) {
    static const char full[] = "record table full";
    mk_platform_log(NULL, 1, full, sizeof full - 1);
    return false;
  }
  char next = e->used && e->slot == 'a' ? 'b' : 'a';
  size_t n = mk_rec_encode(e->used ? e->seq + 1 : 1, key, value, len, file_buf, sizeof file_buf);
  if (n == 0) return false;
  rec_path(key, next, path, sizeof path);
  if (!fs->write(fs->ctx, path, file_buf, n)) return false;
  if (e->used) {
    rec_path(key, e->slot, path, sizeof path);
    fs->remove(fs->ctx, path);  // the new copy already wins on sequence
  }
  e->seq = e->used ? e->seq + 1 : 1;
  e->slot = next;
  e->used = true;
  return true;
}

int mk_records_get(const uint8_t key[MK_KEY_LEN], const uint8_t **value, size_t *len) {
  rec_entry *e = rec_find(key, false);
  if (e == NULL) return 0;
  char path[48];
  rec_path(key, e->slot, path, sizeof path);
  size_t n = 0;
  uint32_t seq;
  uint8_t k[MK_KEY_LEN];
  if (!fs->read(fs->ctx, path, file_buf, sizeof file_buf, &n) ||
      !mk_rec_decode(file_buf, n, &seq, k, value, len)) {
    return -1;
  }
  return 1;
}

static void load_file(void *, const char *name) {
  if (mk_rec_name_class(name) < 0) return;
  char path[48];
  snprintf(path, sizeof path, "%s/%s", MK_REC_DIR, name);
  size_t n = 0;
  uint32_t seq;
  uint8_t key[MK_KEY_LEN];
  const uint8_t *v;
  size_t len;
  if (!fs->read(fs->ctx, path, file_buf, sizeof file_buf, &n) ||
      !mk_rec_decode(file_buf, n, &seq, key, &v, &len)) {
    char msg[64];
    int m = snprintf(msg, sizeof msg, "dropping damaged record %s", name);
    if (m > 0) mk_platform_log(NULL, 1, msg, (size_t)m < sizeof msg ? (size_t)m : sizeof msg - 1);
    fs->remove(fs->ctx, path);
    return;
  }
  char want[MK_REC_NAME_LEN + 1];
  mk_rec_name(key, name[MK_REC_NAME_LEN - 1], want);
  if (strcmp(want, name) != 0) return;  // not where this key lives
  rec_entry *e = rec_find(key, true);
  if (e == NULL) return;
  if (e->used && e->seq >= seq) return;
  e->used = true;
  e->seq = seq;
  e->slot = name[MK_REC_NAME_LEN - 1];
}

// Loads every record file into the table, newest copy of each key.
void mk_records_load() {
  memset(recs, 0, sizeof recs);
  fs->each(fs->ctx, load_file, NULL);
}

void mk_records_each(bool (*fn)(void *ctx, const uint8_t key[MK_KEY_LEN], const uint8_t *value, size_t len),
                     void *ctx) {
  char path[48];
  for (int i = 0; i < MESHKEEP_RECORDS_MAX; i++) {
    if (!recs[i].used) continue;
    rec_path(recs[i].key, recs[i].slot, path, sizeof path);
    size_t n = 0;
    uint32_t seq;
    uint8_t key[MK_KEY_LEN];
    const uint8_t *v;
    size_t len;
    if (!fs->read(fs->ctx, path, file_buf, sizeof file_buf, &n) ||
        !mk_rec_decode(file_buf, n, &seq, key, &v, &len)) {
      continue;
    }
    if (!fn(ctx, key, v, len)) return;
  }
}

struct wipe_ctx {
  bool (*match)(uint8_t cls);
};

static void wipe_stray(void *ctx, const char *name) {
  bool (*match)(uint8_t) = ((struct wipe_ctx *)ctx)->match;
  int cls = mk_rec_name_class(name);
  if (cls < 0 || !match((uint8_t)cls)) return;
  char path[48];
  snprintf(path, sizeof path, "%s/%s", MK_REC_DIR, name);
  fs->remove(fs->ctx, path);
}

bool mk_records_wipe(bool (*match_class)(uint8_t cls)) {
  bool ok = true;
  for (int i = 0; i < MESHKEEP_RECORDS_MAX; i++) {
    if (recs[i].used && match_class(recs[i].key[0])) ok = mk_records_put(recs[i].key, NULL, 0) && ok;
  }
  // Strays the table did not hold, such as an older slot.
  struct wipe_ctx w = {match_class};
  fs->each(fs->ctx, wipe_stray, &w);
  return ok;
}

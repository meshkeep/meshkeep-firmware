// Host test of meshkeep/common/records.cpp over an in-memory filesystem.
#include <map>
#include <string>
#include <vector>

#include <stdio.h>
#include <string.h>

#include "glue.h"
#include "records.h"

static int failures;
#define CHECK(c)                                                    \
  do {                                                              \
    if (!(c)) {                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);           \
      failures++;                                                   \
    }                                                               \
  } while (0)

static std::map<std::string, std::vector<uint8_t> > files;
static bool begin_ok = true;
static bool saw_bad_read_align = false;

static bool fake_begin(void *) { return begin_ok; }

static bool fake_read(void *, const char *path, uint8_t *buf, size_t cap, size_t *n) {
  if ((reinterpret_cast<uintptr_t>(buf) & 3u) != 0) saw_bad_read_align = true;
  std::map<std::string, std::vector<uint8_t> >::const_iterator it = files.find(path);
  if (it == files.end()) return false;
  size_t len = it->second.size();
  *n = len < cap ? len : cap;
  if (*n > 0) memcpy(buf, &it->second[0], *n);
  return *n == len;
}

static bool fake_write(void *, const char *path, const uint8_t *p, size_t n) {
  files[path].assign(p, p + n);
  return true;
}

static bool fake_remove(void *, const char *path) {
  files.erase(path);
  return true;
}

static void fake_each(void *, void (*fn)(void *, const char *), void *fn_ctx) {
  std::vector<std::string> names;
  for (std::map<std::string, std::vector<uint8_t> >::const_iterator it = files.begin(); it != files.end(); ++it) {
    const std::string &path = it->first;
    names.push_back(path.compare(0, 4, "/mk/") == 0 ? path.substr(4) : path);
  }
  for (size_t i = 0; i < names.size(); i++) fn(fn_ctx, names[i].c_str());
}

static const mk_record_fs fake_fs = {NULL, fake_begin, fake_read, fake_write, fake_remove, fake_each};

static std::string rec_path(const uint8_t key[MK_KEY_LEN], char slot) {
  char name[MK_REC_NAME_LEN + 1];
  mk_rec_name(key, slot, name);
  return std::string(MK_REC_DIR) + "/" + name;
}

static void make_key(uint8_t key[MK_KEY_LEN], uint8_t cls, uint8_t id) {
  memset(key, 0, MK_KEY_LEN);
  key[0] = cls;
  key[1] = id;
  key[15] = (uint8_t)(id + 1);
}

static void reset_fs() {
  files.clear();
  begin_ok = true;
  CHECK(mk_records_begin(&fake_fs));
  mk_records_load();
}

static void test_put_get() {
  reset_fs();
  uint8_t key[MK_KEY_LEN];
  make_key(key, 4, 1);
  const uint8_t *v = NULL;
  size_t len = 0;
  CHECK(mk_records_get(key, &v, &len) == 0);

  const uint8_t val1[] = {1, 2, 3, 4};
  CHECK(mk_records_put(key, val1, sizeof val1));
  CHECK(files.count(rec_path(key, 'a')) == 1);
  CHECK(files.count(rec_path(key, 'b')) == 0);
  CHECK(mk_records_get(key, &v, &len) == 1);
  CHECK(len == sizeof val1 && memcmp(v, val1, len) == 0);
  // The file is the record codec's format, sequence 1.
  std::vector<uint8_t> f = files[rec_path(key, 'a')];
  uint32_t seq = 0;
  uint8_t k[MK_KEY_LEN];
  const uint8_t *fv = NULL;
  size_t flen = 0;
  CHECK(mk_rec_decode(&f[0], f.size(), &seq, k, &fv, &flen) == 1);
  CHECK(seq == 1 && memcmp(k, key, MK_KEY_LEN) == 0 && flen == sizeof val1 && memcmp(fv, val1, flen) == 0);

  // A second write goes to the other slot and removes the old copy.
  const uint8_t val2[] = {9, 8, 7};
  CHECK(mk_records_put(key, val2, sizeof val2));
  CHECK(files.count(rec_path(key, 'a')) == 0);
  CHECK(files.count(rec_path(key, 'b')) == 1);
  CHECK(mk_records_get(key, &v, &len) == 1);
  CHECK(len == sizeof val2 && memcmp(v, val2, len) == 0);
  f = files[rec_path(key, 'b')];
  CHECK(mk_rec_decode(&f[0], f.size(), &seq, k, &fv, &flen) == 1 && seq == 2);

  // A third write wraps back to slot a.
  const uint8_t val3[] = {5};
  CHECK(mk_records_put(key, val3, sizeof val3));
  CHECK(files.count(rec_path(key, 'a')) == 1 && files.count(rec_path(key, 'b')) == 0);

  // Delete removes both slots.
  CHECK(mk_records_put(key, NULL, 0));
  CHECK(files.count(rec_path(key, 'a')) == 0 && files.count(rec_path(key, 'b')) == 0);
  CHECK(mk_records_get(key, &v, &len) == 0);
}

static void test_load() {
  uint8_t key[MK_KEY_LEN];
  make_key(key, 5, 2);
  const uint8_t val1[] = {10, 20};
  const uint8_t val2[] = {30, 40, 50};
  uint8_t buf[MK_RECORD_MAX + MK_REC_OVERHEAD];
  const uint8_t *v = NULL;
  size_t len = 0;

  // Newest copy wins: an older copy in slot a and a newer one in slot b.
  reset_fs();
  size_t n1 = mk_rec_encode(1, key, val1, sizeof val1, buf, sizeof buf);
  CHECK(fake_write(NULL, rec_path(key, 'a').c_str(), buf, n1));
  size_t n2 = mk_rec_encode(2, key, val2, sizeof val2, buf, sizeof buf);
  CHECK(fake_write(NULL, rec_path(key, 'b').c_str(), buf, n2));
  mk_records_load();
  CHECK(mk_records_get(key, &v, &len) == 1);
  CHECK(len == sizeof val2 && memcmp(v, val2, len) == 0);

  // Newest copy wins in the other direction too: newer in slot a, older in
  // slot b. Slot a loads first in sorted order, so this catches a missing
  // sequence comparison.
  reset_fs();
  n1 = mk_rec_encode(1, key, val1, sizeof val1, buf, sizeof buf);
  CHECK(fake_write(NULL, rec_path(key, 'b').c_str(), buf, n1));
  n2 = mk_rec_encode(2, key, val2, sizeof val2, buf, sizeof buf);
  CHECK(fake_write(NULL, rec_path(key, 'a').c_str(), buf, n2));
  mk_records_load();
  CHECK(mk_records_get(key, &v, &len) == 1);
  CHECK(len == sizeof val2 && memcmp(v, val2, len) == 0);

  // A damaged record file is dropped and removed.
  reset_fs();
  uint8_t other[MK_KEY_LEN];
  make_key(other, 5, 9);
  std::string bad = rec_path(other, 'a');
  const uint8_t junk[] = {1, 2, 3};
  CHECK(fake_write(NULL, bad.c_str(), junk, sizeof junk));
  mk_records_load();
  CHECK(mk_records_get(other, &v, &len) == 0);
  CHECK(files.count(bad) == 0);

  // A stray file is left alone.
  reset_fs();
  CHECK(fake_write(NULL, "/mk/prefs", junk, sizeof junk));
  mk_records_load();
  CHECK(files.count("/mk/prefs") == 1);

  // A valid record stored under the wrong name is left alone.
  reset_fs();
  uint8_t wrong[MK_KEY_LEN];
  make_key(wrong, 6, 3);
  std::string wrong_path = rec_path(key, 'a');
  size_t nw = mk_rec_encode(1, wrong, val1, sizeof val1, buf, sizeof buf);
  CHECK(fake_write(NULL, wrong_path.c_str(), buf, nw));
  mk_records_load();
  CHECK(mk_records_get(wrong, &v, &len) == 0);
  CHECK(files.count(wrong_path) == 1);
}

static void test_each_and_wipe() {
  reset_fs();
  uint8_t k1[MK_KEY_LEN], k2[MK_KEY_LEN], k3[MK_KEY_LEN], k4[MK_KEY_LEN];
  make_key(k1, 1, 1);
  make_key(k2, 4, 2);
  make_key(k3, 7, 3);
  make_key(k4, MK_CEIL_CLASS, 4);
  const uint8_t v1[] = {1};
  const uint8_t v2[] = {2};
  const uint8_t v3[] = {3};
  const uint8_t v4[] = {4};
  CHECK(mk_records_put(k1, v1, sizeof v1));
  CHECK(mk_records_put(k2, v2, sizeof v2));
  CHECK(mk_records_put(k3, v3, sizeof v3));
  CHECK(mk_records_put(k4, v4, sizeof v4));

  struct each_ctx {
    int n;
    uint8_t classes[8];
  } ec = {0, {0}};
  mk_records_each(
      [](void *ctx, const uint8_t key[MK_KEY_LEN], const uint8_t *v, size_t len) -> bool {
        each_ctx *c = (each_ctx *)ctx;
        if (c->n < 8) c->classes[c->n] = key[0];
        c->n++;
        (void)v;
        (void)len;
        return true;
      },
      &ec);
  CHECK(ec.n == 4);
  CHECK(ec.classes[0] == 1);
  CHECK(ec.classes[1] == 4);
  CHECK(ec.classes[2] == 7);
  CHECK(ec.classes[3] == MK_CEIL_CLASS);

  // Strays: one of a wiped class, one of a kept class.
  uint8_t stray_wipe[MK_KEY_LEN], stray_keep[MK_KEY_LEN];
  make_key(stray_wipe, 6, 5);
  make_key(stray_keep, 2, 6);
  uint8_t buf[MK_RECORD_MAX + MK_REC_OVERHEAD];
  size_t n = mk_rec_encode(1, stray_wipe, v2, sizeof v2, buf, sizeof buf);
  CHECK(fake_write(NULL, rec_path(stray_wipe, 'a').c_str(), buf, n));
  n = mk_rec_encode(1, stray_keep, v2, sizeof v2, buf, sizeof buf);
  CHECK(fake_write(NULL, rec_path(stray_keep, 'a').c_str(), buf, n));

  CHECK(mk_records_wipe([](uint8_t cls) { return (cls >= 4 && cls <= 7) || cls == MK_CEIL_CLASS; }));
  const uint8_t *v = NULL;
  size_t len = 0;
  CHECK(mk_records_get(k1, &v, &len) == 1);
  CHECK(mk_records_get(k2, &v, &len) == 0);
  CHECK(mk_records_get(k3, &v, &len) == 0);
  CHECK(mk_records_get(k4, &v, &len) == 0);
  CHECK(files.count(rec_path(stray_wipe, 'a')) == 0);
  CHECK(files.count(rec_path(stray_keep, 'a')) == 1);
}

static void test_full_and_unreadable() {
  reset_fs();
  uint8_t key[MK_KEY_LEN];
  const uint8_t val[] = {1};
  for (int i = 0; i < MESHKEEP_RECORDS_MAX; i++) {
    make_key(key, 1, (uint8_t)i);
    CHECK(mk_records_put(key, val, sizeof val));
  }
  make_key(key, 1, 200);
  CHECK(!mk_records_put(key, val, sizeof val));
  const uint8_t *v = NULL;
  size_t len = 0;
  CHECK(mk_records_get(key, &v, &len) == 0);
  // A full table still deletes.
  make_key(key, 1, 0);
  CHECK(mk_records_put(key, NULL, 0));
  CHECK(mk_records_put(key, val, sizeof val));

  // Corrupt the current copy: get reports unreadable.
  std::string path = rec_path(key, 'a');
  CHECK(files.count(path) == 1);
  files[path][0] ^= 0xFF;
  CHECK(mk_records_get(key, &v, &len) == -1);
}

static void test_record_read_buffer_aligned() {
  // nRF52 LittleFS reads of 256 bytes or more go straight to QSPI DMA,
  // which needs a 4-byte aligned destination (spec #343).
  CHECK(mk_records_buf_align() >= 4);
  reset_fs();
  saw_bad_read_align = false;
  uint8_t key[MK_KEY_LEN];
  make_key(key, 1, 31);
  std::vector<uint8_t> big(800, 0x5a);
  CHECK(mk_records_put(key, &big[0], big.size()));
  const uint8_t *v = NULL;
  size_t len = 0;
  CHECK(mk_records_get(key, &v, &len) == 1);
  CHECK(len == big.size() && memcmp(v, &big[0], len) == 0);
  mk_records_load();
  struct each_ctx {
    int n;
  } ec = {0};
  mk_records_each(
      [](void *ctx, const uint8_t[MK_KEY_LEN], const uint8_t *, size_t) -> bool {
        ((each_ctx *)ctx)->n++;
        return true;
      },
      &ec);
  CHECK(ec.n == 1);
  CHECK(!saw_bad_read_align);
}

static void test_begin_fail() {
  files.clear();
  begin_ok = false;
  CHECK(!mk_records_begin(&fake_fs));
  begin_ok = true;
}

int main() {
  test_put_get();
  test_load();
  test_each_and_wipe();
  test_full_and_unreadable();
  test_record_read_buffer_aligned();
  test_begin_fail();
  if (failures) {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("records tests passed\n");
  return 0;
}

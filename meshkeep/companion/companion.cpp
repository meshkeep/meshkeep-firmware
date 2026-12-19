// The companion role on MeshCore's stock companion firmware: the core
// member role, its keyed records and event journal on the companion's
// filesystem, and the companion sub-protocol server (D7, D9, D10). All core
// calls run in the loop task. Any start failure leaves the core off and the
// image running as a stock companion.
#include "companion.h"

#include <Arduino.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "MkRtc.h"
#include "MkSerialTap.h"
#include "clock.h"
#include "glue.h"
#include "jcache.h"
#include "platform.h"
#include "records.h"
#include "stack.h"

#if defined(ESP32)
#include <SPIFFS.h>
#include <esp_system.h>
#elif defined(NRF52_PLATFORM)
#include <nrf.h>
#endif

#if defined(QSPIFLASH)
#include <CustomLFS_QSPIFlash.h>
using namespace Adafruit_LittleFS_Namespace;
#elif defined(EXTRAFS)
#include <CustomLFS.h>
using namespace Adafruit_LittleFS_Namespace;
extern CustomLFS ExtraFS;
#elif !defined(ESP32)
#error "Meshkeep companion: no platform filesystem for this board"
#endif

#if MESHKEEP_RECORDS_MAX < 96
#error "a companion record table holds 96 entries (D9)"
#endif

// D9: 64 KB on ESP32-S3, 32 KB with QSPI flash, 16 KB on upstream's ExtraFS.
#if defined(ESP32)
static const uint32_t JOURNAL_BYTES = 64 * 1024;
#elif defined(QSPIFLASH)
static const uint32_t JOURNAL_BYTES = 32 * 1024;
#else
static const uint32_t JOURNAL_BYTES = 16 * 1024;
#endif

// Free heap kept for MeshCore, BLE and WiFi beside the core's budget, as
// the probe images' reserve.
#ifndef MESHKEEP_HEAP_RESERVE
#if defined(ESP32)
#define MESHKEEP_HEAP_RESERVE (64 * 1024)
#else
#define MESHKEEP_HEAP_RESERVE (16 * 1024)
#endif
#endif

// Member channels: 2 on ESP32. The nRF52840 boards have about 31 KB of heap
// budget, one channel's worst case under the core's small profile, so they
// hold 1; mk_init refuses a member role the budget cannot hold (spec #343).
#if defined(ESP32)
static const uint8_t MAX_MEMBER_CHANNELS = 2;
#else
static const uint8_t MAX_MEMBER_CHANNELS = 1;
#endif

static mk_core *core;
static bool running;
static char off_reason[96];
static mk_heap heap_fig;
static size_t heap_budget;
static size_t fs_free_at_start;
static uint32_t journal_existing_at_start;
static uint32_t restored_count;
static uint8_t out_buf[MK_RECORD_MAX];
static mk_journal_ops journal_ops;
static mk_platform plat;
static MkRtc *rtc_wrap;
static uint64_t core_start_ms;
static bool core_started;
static bool boot_counter_cleared;

// ---- Filesystem (records and journal under /mk) ----

#if defined(ESP32)
static bool fs_begin() {
  return true;  // upstream companion setup has mounted SPIFFS
}
static bool fs_read(const char *path, uint8_t *buf, size_t cap, size_t *n) {
  if (!SPIFFS.exists(path)) return false;
  fs::File f = SPIFFS.open(path, "r");
  if (!f) return false;
  *n = f.read(buf, cap);
  bool whole = f.available() == 0;
  f.close();
  return whole;
}
static bool fs_write(const char *path, const uint8_t *p, size_t n) {
  fs::File f = SPIFFS.open(path, "w");
  if (!f) return false;
  size_t w = f.write(p, n);
  f.flush();
  f.close();
  return w == n;
}
static bool fs_append(const char *path, const uint8_t *p, size_t n) {
  fs::File f = SPIFFS.open(path, "a");
  if (!f) return false;
  size_t w = f.write(p, n);
  f.flush();
  f.close();
  return w == n;
}
static bool fs_remove(const char *path) {
  return !SPIFFS.exists(path) || SPIFFS.remove(path);
}
static int32_t fs_size(const char *path) {
  if (!SPIFFS.exists(path)) return 0;
  fs::File f = SPIFFS.open(path, "r");
  if (!f) return -1;
  size_t s = f.size();
  f.close();
  return (int32_t)s;
}
static bool fs_seek_read(const char *path, uint32_t off, uint8_t *buf, size_t len) {
  fs::File f = SPIFFS.open(path, "r");
  if (!f) return false;
  bool ok = f.seek(off);
  size_t r = ok ? f.read(buf, len) : 0;
  f.close();
  return ok && r == len;
}
template <typename F> static void fs_each(F fn) {
  fs::File root = SPIFFS.open("/");
  if (!root) return;
  for (fs::File f = root.openNextFile(); f; f = root.openNextFile()) {
    char name[40];
    snprintf(name, sizeof name, "%s", f.name());
    f.close();
    fn(name);
  }
}
static size_t fs_free_bytes() {
  size_t total = SPIFFS.totalBytes();
  size_t used = SPIFFS.usedBytes();
  return total > used ? total - used : 0;
}
static void fs_norm_path(const char *in, char *out, size_t cap) {
  while (*in == '/') in++;
  snprintf(out, cap, "/%s", in);
}
static bool fs_first_under(const char *prefix, char *out, size_t cap) {
  fs::File root = SPIFFS.open("/");
  if (!root) return false;
  bool found = false;
  for (fs::File f = root.openNextFile(); f; f = root.openNextFile()) {
    const char *p = f.path();
    bool match = false;
    if (p != NULL) {
      char path[48];
      fs_norm_path(p, path, sizeof path);
      if (strncmp(path, prefix, strlen(prefix)) == 0) {
        snprintf(out, cap, "%s", path);
        match = true;
      }
    }
    f.close();
    if (match) {
      found = true;
      break;
    }
  }
  root.close();
  return found;
}
static bool fs_move_mk_aside() {
  for (;;) {
    char path[48];
    if (!fs_first_under("/mk.bad/", path, sizeof path)) break;
    if (!SPIFFS.remove(path)) return false;
  }
  for (;;) {
    char path[48];
    if (!fs_first_under("/mk/", path, sizeof path)) break;
    char to[48];
    snprintf(to, sizeof to, "/mk.bad/%s", path + 4);
    if (SPIFFS.exists(to) && !SPIFFS.remove(to)) return false;
    if (!SPIFFS.rename(path, to)) return false;
  }
  return true;
}
#else
#if defined(QSPIFLASH)
#define MK_FS QSPIFlash
// QSPI LittleFS reads of a 256-byte cache window go straight to
// nrfx_qspi_read, which refuses an unaligned destination. Bounce every read
// through this aligned buffer so no caller can trip it (spec #343).
alignas(4) static uint8_t fs_bounce[256];
static_assert(alignof(fs_bounce) >= 4, "QSPI reads need 4-byte alignment");
#else
#define MK_FS ExtraFS
#endif
static bool fs_begin() {
#if defined(QSPIFLASH)
  if (!QSPIFlash._qspi_initialized) return false;
#endif
  if (!MK_FS.exists(MK_REC_DIR)) MK_FS.mkdir(MK_REC_DIR);
  return MK_FS.exists(MK_REC_DIR);
}
static bool fs_read(const char *path, uint8_t *buf, size_t cap, size_t *n) {
  File f = MK_FS.open(path, FILE_O_READ);
  if (!f) return false;
  size_t done = 0;
#if defined(QSPIFLASH)
  while (done < cap) {
    size_t want = cap - done;
    if (want > sizeof fs_bounce) want = sizeof fs_bounce;
    int r = f.read(fs_bounce, (uint16_t)want);
    if (r <= 0) break;
    memcpy(buf + done, fs_bounce, (size_t)r);
    done += (size_t)r;
  }
#else
  int r = f.read(buf, (uint16_t)cap);
  if (r > 0) done = (size_t)r;
#endif
  *n = done;
  bool whole = f.available() == 0;
  f.close();
  return whole;
}
static bool fs_write(const char *path, const uint8_t *p, size_t n) {
  MK_FS.remove(path);  // FILE_O_WRITE appends
  File f = MK_FS.open(path, FILE_O_WRITE);
  if (!f) return false;
  size_t w = f.write(p, n);
  f.flush();
  f.close();
  return w == n;
}
static bool fs_append(const char *path, const uint8_t *p, size_t n) {
  File f = MK_FS.open(path, FILE_O_WRITE);  // seeks to the end on open
  if (!f) return false;
  size_t w = f.write(p, n);
  f.flush();
  f.close();
  return w == n;
}
static bool fs_remove(const char *path) {
  return !MK_FS.exists(path) || MK_FS.remove(path);
}
static int32_t fs_size(const char *path) {
  if (!MK_FS.exists(path)) return 0;
  File f = MK_FS.open(path, FILE_O_READ);
  if (!f) return -1;
  uint32_t s = f.size();
  f.close();
  return (int32_t)s;
}
static bool fs_seek_read(const char *path, uint32_t off, uint8_t *buf, size_t len) {
  File f = MK_FS.open(path, FILE_O_READ);
  if (!f) return false;
  bool ok = f.seek(off);
  size_t done = 0;
#if defined(QSPIFLASH)
  while (ok && done < len) {
    size_t want = len - done;
    if (want > sizeof fs_bounce) want = sizeof fs_bounce;
    int r = f.read(fs_bounce, (uint16_t)want);
    if (r <= 0) break;
    memcpy(buf + done, fs_bounce, (size_t)r);
    done += (size_t)r;
  }
#else
  int r = ok ? f.read(buf, (uint16_t)len) : 0;
  if (r > 0) done = (size_t)r;
#endif
  f.close();
  return ok && done == len;
}
template <typename F> static void fs_each(F fn) {
  File dir = MK_FS.open(MK_REC_DIR, FILE_O_READ);
  if (!dir) return;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    char name[40];
    snprintf(name, sizeof name, "%s", f.name());
    f.close();
    fn(name);
  }
  dir.close();
}
static int count_lfs_used(void *p, lfs_block_t block) {
  (void)block;
  (*(uint32_t *)p)++;
  return 0;
}
static size_t fs_free_bytes() {
  lfs_t *lfs = MK_FS._getFS();
  uint32_t used = 0;
  if (lfs_traverse(lfs, count_lfs_used, &used) != 0) return 0;
  const struct lfs_config *cfg = lfs->cfg;
  if (cfg == NULL || cfg->block_count <= used) return 0;
  return (size_t)(cfg->block_count - used) * (size_t)cfg->block_size;
}
static bool fs_dir_first(const char *dir, char *name, size_t cap, bool *is_dir) {
  File d = MK_FS.open(dir, FILE_O_READ);
  if (!d) return false;
  bool found = false;
  File f = d.openNextFile();
  if (f) {
    snprintf(name, cap, "%s", f.name());
    if (is_dir != NULL) *is_dir = f.isDirectory();
    found = true;
    f.close();
  }
  d.close();
  return found;
}
static bool fs_remove_tree(const char *dir) {
  for (;;) {
    char name[48];
    bool is_dir = false;
    if (!fs_dir_first(dir, name, sizeof name, &is_dir)) break;
    char path[64];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (is_dir) {
      if (!fs_remove_tree(path)) return false;
    } else if (!MK_FS.remove(path)) {
      return false;
    }
  }
  return MK_FS.rmdir(dir);
}
static bool fs_move_mk_aside() {
  if (MK_FS.exists("/mk.bad")) {
    if (!fs_remove_tree("/mk.bad")) return false;
  }
  if (!MK_FS.exists("/mk")) return true;
  if (!MK_FS.mkdir("/mk.bad")) return false;
  for (;;) {
    char name[48];
    bool is_dir = false;
    if (!fs_dir_first("/mk", name, sizeof name, &is_dir)) break;
    if (is_dir) return false;
    char from[64], to[64];
    snprintf(from, sizeof from, "/mk/%s", name);
    snprintf(to, sizeof to, "/mk.bad/%s", name);
    if (!MK_FS.rename(from, to)) return false;
  }
  if (!MK_FS.rmdir("/mk")) return false;
  return MK_FS.mkdir("/mk") || MK_FS.exists("/mk");
}
#endif

// ---- Panic loop guard ----

static const char *BOOT_COUNT_PATH = "/mk/boot";
static bool storage_fault;

static uint8_t read_boot_count() {
  uint8_t buf[1];
  size_t n = 0;
  if (fs_read(BOOT_COUNT_PATH, buf, sizeof buf, &n) && n == 1) return buf[0];
  return 0;
}

static bool write_boot_count(uint8_t count) {
  if (count == 0) return fs_remove(BOOT_COUNT_PATH);
  return fs_write(BOOT_COUNT_PATH, &count, 1);
}

#if defined(ESP32)
static int reset_reason_was_panic() {
  esp_reset_reason_t r = esp_reset_reason();
  return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT;
}
#elif defined(NRF52_PLATFORM)
static_assert((POWER_RESETREAS_DOG_Msk | POWER_RESETREAS_LOCKUP_Msk) ==
                  (MK_PANIC_NRF_RESET_DOG | MK_PANIC_NRF_RESET_LOCKUP),
              "nRF52 RESETREAS panic bits");
static int reset_reason_was_panic() {
  // The Adafruit core captures RESETREAS and clears the register in init(),
  // before setup() and board.begin(); read its captured value.
  return mk_panic_guard_nrf_reset(readResetReason());
}
#else
static int reset_reason_was_panic() {
  return 0;
}
#endif

// Companion-only panic hook: count the panic before the platform logs and
// reboots, so a plain boot or USB reset never increments the counter.
static void companion_panic(void *ctx, const char *msg, size_t len) {
  uint64_t run_ms = 0;
  if (core_started) {
    uint64_t now = mk_platform_mono_ms();
    if (now >= core_start_ms) run_ms = now - core_start_ms;
  }
  uint8_t next = mk_panic_guard_panic(read_boot_count(), run_ms);
  write_boot_count(next);
  mk_platform_panic(ctx, msg, len);
}

// Returns 0 to start normally, 1 when the guard moved /mk aside, -1 when a
// trip could not move /mk (start is refused rather than mixing old and new
// records in /mk).
static int panic_guard_boot() {
  uint8_t stored = read_boot_count();
  int was_panic = reset_reason_was_panic();
  bool trip = mk_panic_guard_boot(&stored, was_panic) != 0;
  if (was_panic && !trip && !write_boot_count(stored)) {
    Serial.println("meshkeep: boot counter not written");
  }
  if (!trip) return 0;
  if (!fs_move_mk_aside()) return -1;
  storage_fault = true;
  return 1;
}

static bool rfs_begin(void *) {
  return fs_begin();
}
static bool rfs_read(void *, const char *path, uint8_t *buf, size_t cap, size_t *n) {
  return fs_read(path, buf, cap, n);
}
static bool rfs_write(void *, const char *path, const uint8_t *p, size_t n) {
  return fs_write(path, p, n);
}
static bool rfs_remove(void *, const char *path) {
  return fs_remove(path);
}
static void rfs_each(void *, void (*fn)(void *, const char *), void *fn_ctx) {
  fs_each([&](const char *name) { fn(fn_ctx, name); });
}
static const mk_record_fs rec_fs = {NULL, rfs_begin, rfs_read, rfs_write, rfs_remove, rfs_each};

// ---- Journal files /mk/j0 and /mk/j1 ----

static const char *journal_path(uint8_t file) {
  return file == 0 ? "/mk/j0" : "/mk/j1";
}
static int32_t journal_len(void *, uint8_t file) {
  if (file > 1) return -1;
  return fs_size(journal_path(file));
}
// One window of a journal file on ESP32, so the core's small reads cost one
// SPIFFS open per window rather than several per event (jcache.h, spec
// #343). Not on nRF52: through it the Wio Tracker L1 returned no events for a
// READ_EVENTS cursor past the first few, while direct reads work, and its
// LittleFS start was never the slow one.
#if defined(ESP32)
static uint8_t jcache_buf[2048];
static mk_jcache jcache = {jcache_buf, sizeof jcache_buf, -1, 0, 0};

static bool jcache_fill(void *, uint8_t file, uint32_t off, uint8_t *buf, uint32_t want) {
  return fs_seek_read(journal_path(file), off, buf, want);
}
static int32_t jcache_size(void *, uint8_t file) {
  return fs_size(journal_path(file));
}
static int32_t journal_read(void *, uint8_t file, uint32_t off, uint8_t *buf, size_t len) {
  if (file > 1) return -1;
  return mk_jcache_read(&jcache, file, off, buf, len, jcache_size, jcache_fill, NULL);
}
static void journal_changed(uint8_t file) {
  mk_jcache_drop(&jcache, file);
}
#else
static int32_t journal_read(void *, uint8_t file, uint32_t off, uint8_t *buf, size_t len) {
  if (file > 1) return -1;
  return fs_seek_read(journal_path(file), off, buf, len) ? 0 : -1;
}
static void journal_changed(uint8_t) {}
#endif
static int32_t journal_append(void *, uint8_t file, const uint8_t *buf, size_t len) {
  if (file > 1) return -1;
  journal_changed(file);
  bool ok = fs_append(journal_path(file), buf, len);
#if defined(MESHKEEP_BENCH)
  Serial.printf("mkdiag: journal append file %u len %u ok %d\r\n", (unsigned)file, (unsigned)len, ok ? 1 : 0);
#endif
  return ok ? 0 : -1;
}
static int32_t journal_reset(void *, uint8_t file) {
  if (file > 1) return -1;
  journal_changed(file);
  bool ok = fs_remove(journal_path(file));
#if defined(MESHKEEP_BENCH)
  Serial.printf("mkdiag: journal reset file %u ok %d\r\n", (unsigned)file, ok ? 1 : 0);
#endif
  return ok ? 0 : -1;
}

// ---- Time ----

static void set_reason(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(off_reason, sizeof off_reason, fmt, ap);
  va_end(ap);
}

// The image build time in Unix seconds, from the compiler's date and time.
static uint32_t build_unix() {
  static uint32_t cached;
  if (cached == 0) {
    char mon[4] = {0};
    int day = 1, year = 1970, hh = 0, mm = 0, ss = 0;
    sscanf(__DATE__, "%3s %d %d", mon, &day, &year);
    sscanf(__TIME__, "%d:%d:%d", &hh, &mm, &ss);
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    int month = 1;
    for (int i = 0; i < 12; i++) {
      if (strncmp(mon, months + i * 3, 3) == 0) {
        month = i + 1;
        break;
      }
    }
    int y = year - (month <= 2 ? 1 : 0);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (unsigned)(month + (month > 2 ? -3 : 9)) + 2) / 5 + (unsigned)day - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = (long)era * 146097 + (long)doe - 719468;
    cached = (uint32_t)(days * 86400L + hh * 3600 + mm * 60 + ss);
  }
  return cached;
}

static mk_now now_ms() {
  mk_now n;
  n.mono_ms = mk_platform_mono_ms();
  uint32_t rtc_now = rtc_wrap != NULL ? rtc_wrap->getCurrentTime() : 0;
  bool saw_set = rtc_wrap != NULL && rtc_wrap->saw_set();
  n.unix_s = mk_clock_rtc_counts(rtc_now, build_unix(), saw_set ? 1 : 0) ? rtc_now : 0;
  return n;
}

// ---- Taps ----

static const int MAX_TAPS = 8;
static MkSerialTap *taps[MAX_TAPS];
static int tap_count;

void mk_companion_add_tap(MkSerialTap *tap) {
  if (tap == NULL) return;
  for (int i = 0; i < tap_count; i++) {
    if (taps[i] == tap) return;
  }
  if (tap_count < MAX_TAPS) taps[tap_count++] = tap;
}

static MkSerialTap *find_tap(uint8_t transport, uint8_t client) {
  for (int i = 0; i < tap_count; i++) {
    if (taps[i]->transport() == transport && taps[i]->client() == client) return taps[i];
  }
  return NULL;
}

void mk_companion_set_rtc(MkRtc *rtc) {
  rtc_wrap = rtc;
}

// ---- Core output draining ----

static void on_event(const uint8_t *ev, size_t len) {
  if (len < 2 || ev[0] != MK_FORMAT_2) return;
  if (ev[1] == MK_EV_STORAGE_FAULT) {
    Serial.println("meshkeep: storage fault");
  } else if (ev[1] == MK_EV_STORAGE_RECOVERED) {
    Serial.println("meshkeep: storage recovered");
  }
}

static void drain_outputs() {
  if (core == NULL) return;
  for (;;) {
    uint8_t kind = 0, key[MK_KEY_LEN];
    size_t len = 0;
    int32_t r = mk_poll_output(core, &kind, key, out_buf, sizeof out_buf, &len);
    if (r <= 0) {
      if (r < 0) Serial.printf("meshkeep: output error %ld\r\n", (long)r);
      return;
    }
    if (kind == MK_OUT_PERSIST) {
      bool ok = mk_records_put(key, out_buf, len);
      if (!ok) Serial.printf("meshkeep: record class %u not written\r\n", (unsigned)key[0]);
#if defined(MESHKEEP_BENCH)
      Serial.printf("mkdiag: persist class %u len %u ok %d\r\n", (unsigned)key[0], (unsigned)len, ok ? 1 : 0);
#endif
      mk_persist_done(core, now_ms(), ok);
    } else if (kind == MK_OUT_EVENT) {
      on_event(out_buf, len);
    }
  }
}

// ---- Start ----

struct restore_ctx {
  uint32_t count;
  bool failed;
  uint8_t bad_class;
  int32_t bad_r;
};

static bool restore_record(void *ctx, const uint8_t key[MK_KEY_LEN], const uint8_t *v, size_t len) {
  restore_ctx *rc = (restore_ctx *)ctx;
  int32_t r = mk_restore(core, key, v, len);
  if (r != MK_OK) {
    rc->failed = true;
    rc->bad_class = key[0];
    rc->bad_r = r;
    return false;
  }
  rc->count++;
  return true;
}

static bool start_core(const uint8_t own_prefix[4]) {
  if (!fs_begin()) {
    set_reason("record filesystem did not mount");
    return false;
  }
  int guard = panic_guard_boot();
  if (guard < 0) {
    set_reason("records could not be moved to /mk.bad");
    return false;
  }
  bool records_aside = guard > 0;
  if (records_aside) Serial.println("meshkeep: panic guard moved /mk to /mk.bad");
  if (!mk_records_begin(&rec_fs)) {
    set_reason("record filesystem did not mount");
    return false;
  }
  if (!records_aside) mk_records_load();
  fs_free_at_start = fs_free_bytes();
  int32_t j0 = journal_len(NULL, 0);
  int32_t j1 = journal_len(NULL, 1);
  if (j0 < 0 || j1 < 0) {
    set_reason("journal files unreadable");
    return false;
  }
  journal_existing_at_start = (uint32_t)j0 + (uint32_t)j1;
  if (!mk_companion_journal_space_ok((uint32_t)fs_free_at_start, (uint32_t)j0, (uint32_t)j1,
                                     JOURNAL_BYTES)) {
    set_reason("filesystem free %lu plus journal files %lu below journal %lu",
               (unsigned long)fs_free_at_start, (unsigned long)journal_existing_at_start,
               (unsigned long)JOURNAL_BYTES);
    return false;
  }
  memset(&journal_ops, 0, sizeof journal_ops);
  journal_ops.ctx = NULL;
  journal_ops.size_bytes = JOURNAL_BYTES;
  journal_ops.len = journal_len;
  journal_ops.read = journal_read;
  journal_ops.append = journal_append;
  journal_ops.reset = journal_reset;

  memset(&plat, 0, sizeof plat);
  plat.size = sizeof plat;
  plat.random = mk_platform_random;
  plat.alloc = mk_platform_alloc;
  plat.realloc = mk_platform_realloc;
  plat.free = mk_platform_free;
  plat.heap_budget = heap_budget;
  plat.log = mk_platform_log;
  plat.panic = companion_panic;
  plat.max_member_channels = MAX_MEMBER_CHANNELS;
  plat.journal = &journal_ops;
  memcpy(plat.own_prefix, own_prefix, 4);
  plat.features = 0;  // no ESP-NOW

  // ESP32 entropy source on before mk_init (meshkeep-spec#228).
  mk_platform_entropy_begin();
  int32_t r = mk_init(MK_ABI_MAJOR, MK_ABI_MINOR, &plat, &core);
  if (r != MK_OK) {
    if (r == MK_ERR_ARG) {
      // mk_init also refuses other bad platform fields, so state the
      // figures without naming the cause (spec #343).
      set_reason("core init refused (%ld); heap budget %lu, channels %u", (long)r,
                 (unsigned long)heap_budget, (unsigned)MAX_MEMBER_CHANNELS);
    } else {
      set_reason("core init failed (%ld)", (long)r);
    }
    core = NULL;
    mk_platform_entropy_end();
    return false;
  }
  restore_ctx rc = {0, false, 0, MK_OK};
  if (!records_aside) {
    mk_records_each(restore_record, &rc);
    if (rc.failed) {
      set_reason("record class %u not restored (%ld)", (unsigned)rc.bad_class, (long)rc.bad_r);
      core = NULL;
      mk_platform_entropy_end();
      return false;
    }
  }
  mk_now start_now = now_ms();
  r = mk_start(core, start_now);
  mk_platform_entropy_end();
  if (r != MK_OK) {
    if (r == MK_ERR_VERSION) {
      set_reason("records from a newer firmware (%ld)", (long)r);
    } else {
      set_reason("core start failed (%ld)", (long)r);
    }
    core = NULL;
    return false;
  }
  restored_count = rc.count;
  core_start_ms = start_now.mono_ms;
  core_started = true;
  boot_counter_cleared = false;
  return true;
}

void mk_companion_begin(const uint8_t own_prefix[4]) {
  running = false;
  core = NULL;
  core_started = false;
  off_reason[0] = 0;
  mk_heap_init(&heap_fig);
  mk_platform_heap_read(&heap_fig);
  heap_fig.start_free = heap_fig.free_now;
  size_t free_heap = heap_fig.free_now;
  size_t largest = heap_fig.largest;
  heap_budget = free_heap > MESHKEEP_HEAP_RESERVE ? free_heap - MESHKEEP_HEAP_RESERVE : 0;
  bool ok = false;
  if (free_heap <= MESHKEEP_HEAP_RESERVE) {
    set_reason("heap free %lu not above reserve %lu", (unsigned long)free_heap,
               (unsigned long)MESHKEEP_HEAP_RESERVE);
  } else {
    ok = start_core(own_prefix);
  }
  running = ok;
  if (!ok) {
    Serial.printf("meshkeep: companion off: %s\r\n", off_reason);
    return;
  }
  drain_outputs();
  if (storage_fault) Serial.println("meshkeep: storage fault");
  Serial.printf("meshkeep: heap free %lu, largest %lu, reserve %lu, budget %lu\r\n",
                (unsigned long)free_heap, (unsigned long)largest, (unsigned long)MESHKEEP_HEAP_RESERVE,
                (unsigned long)heap_budget);
  Serial.printf(
      "meshkeep: records restored %lu of %d, journal %lu bytes, filesystem free %lu, journal files %lu\r\n",
      (unsigned long)restored_count, (int)MESHKEEP_RECORDS_MAX, (unsigned long)JOURNAL_BYTES,
      (unsigned long)fs_free_at_start, (unsigned long)journal_existing_at_start);
  Serial.printf("meshkeep: loop stack %lu bytes, %lu never used\r\n", (unsigned long)mk_loop_stack_size(),
                (unsigned long)mk_loop_stack_free());
  Serial.println("meshkeep: companion on");
}

// ---- Loop and hooks ----

static uint8_t proto_frame[MK_PROTO_FRAME_MAX];

static void drain_proto() {
  if (core == NULL || !running) return;
  // Keep one outgoing Meshkeep frame in flight across the links so a frame
  // is never dropped when its link is busy.
  for (int i = 0; i < tap_count; i++) {
    if (taps[i]->has_held()) return;
  }
  uint8_t transport = 0, client = 0, flags = 0;
  size_t len = 0;
  int32_t r = mk_proto_poll(core, now_ms(), &transport, &client, proto_frame, sizeof proto_frame, &len,
                            &flags);
  if (r <= 0) {
    if (r < 0) Serial.printf("meshkeep: reply error %ld\r\n", (long)r);
    return;
  }
  if (storage_fault) mk_companion_mark_storage_fault(proto_frame, len);
  MkSerialTap *tap = find_tap(transport, client);
  if (tap == NULL || !mk_tap_hold(tap->state(), proto_frame, len, flags)) {
    Serial.printf("meshkeep: dropped a Meshkeep frame for transport %u client %u\r\n", (unsigned)transport,
                  (unsigned)client);
  }
}

void mk_companion_loop() {
  mk_platform_heap_read(&heap_fig);  // the nRF52 minimum is the lowest sample
  for (int i = 0; i < tap_count; i++) taps[i]->pump();
  if (!running || core == NULL) return;
  uint32_t taken = 0;
  if (mk_clock_take(core, &taken) == 1 && rtc_wrap != NULL) {
    uint32_t now = rtc_wrap->getCurrentTime();
    uint32_t next = mk_clock_forward(now, taken);
    if (next != 0) rtc_wrap->setCurrentTime(next);  // forwards only
  }
  mk_now n = now_ms();
  if (!boot_counter_cleared && n.mono_ms >= core_start_ms &&
      mk_panic_guard_clear(n.mono_ms - core_start_ms)) {
    bool ok = write_boot_count(0);
    if (!ok) {
      uint8_t zero = 0;
      ok = fs_write(BOOT_COUNT_PATH, &zero, 1);
    }
    if (ok) boot_counter_cleared = true;
  }
  if (mk_next_deadline(core) <= n.mono_ms) mk_tick(core, n);
  drain_outputs();
  drain_proto();
#if defined(MESHKEEP_BENCH)
  static uint64_t diag_at;
  if (n.mono_ms >= diag_at) {
    diag_at = n.mono_ms + 5000;
    mk_status st;
    memset(&st, 0, sizeof st);
    st.size = sizeof st;
    int32_t sr = mk_status_read(core, &st);
    int held = 0;
    for (int i = 0; i < tap_count; i++) held |= taps[i]->has_held() ? 1 : 0;
    Serial.printf("mkdiag: t %lu unix %lu sr %ld outbox %lu out_wait %lu tx_wait %lu faults %02x err %ld tap_held %d\r\n",
                  (unsigned long)(n.mono_ms / 1000), (unsigned long)n.unix_s, (long)sr,
                  (unsigned long)st.outbox_messages, (unsigned long)st.outputs_waiting,
                  (unsigned long)st.tx_waiting, (unsigned)st.faults, (long)st.last_error, held);
  }
#endif
}

void mk_companion_rx(const uint8_t *raw, int len, float snr, float rssi) {
  if (!running || core == NULL || len <= 0) return;
  mk_rx(core, now_ms(), raw, (size_t)len, (int8_t)(snr * 4.0f), (int16_t)rssi);
}

int mk_companion_poll_tx(uint8_t *buf, size_t cap, size_t *len, uint8_t *tx_class, uint32_t *handle,
                         int *has_handle) {
  if (!running || core == NULL) return 0;
  mk_now n = now_ms();
  if (mk_next_deadline(core) <= n.mono_ms) mk_tick(core, n);
  drain_outputs();
  int32_t r = mk_poll_tx(core, n, buf, cap, len, tx_class);
  if (r < 0) {
    Serial.printf("meshkeep: transmit error %ld\r\n", (long)r);
    return 0;
  }
  if (r != 1) return 0;
  uint32_t h = 0;
  int has = mk_last_tx_handle(core, &h);
#if defined(MESHKEEP_BENCH)
  Serial.printf("mkdiag: tx len %u class %u handle %d %lx\r\n", (unsigned)*len, (unsigned)*tx_class, has, (unsigned long)h);
#endif
  if (handle != NULL) *handle = h;
  if (has_handle != NULL) *has_handle = has == 1 ? 1 : 0;
  return 1;
}

void mk_companion_transmitted(uint32_t handle) {
  if (!running || core == NULL) return;
  uint8_t cmd[6];
  cmd[0] = MK_FORMAT_2;
  cmd[1] = MK_CMD_TRANSMITTED;
  cmd[2] = (uint8_t)handle;
  cmd[3] = (uint8_t)(handle >> 8);
  cmd[4] = (uint8_t)(handle >> 16);
  cmd[5] = (uint8_t)(handle >> 24);
  int32_t r = mk_command(core, now_ms(), cmd, sizeof cmd);
  if (r != MK_OK) Serial.printf("meshkeep: transmitted error %ld\r\n", (long)r);
#if defined(MESHKEEP_BENCH)
  Serial.printf("mkdiag: transmitted %lx r %ld\r\n", (unsigned long)handle, (long)r);
#endif
}

int mk_companion_running() {
  return running ? 1 : 0;
}

int mk_companion_proto_rx(uint8_t transport, uint8_t client, const uint8_t *frame, size_t len) {
  if (!running || core == NULL) return 0;
  int32_t r = mk_proto_rx(core, now_ms(), transport, client, frame, len);
  return r == 1 ? 1 : 0;
}

void mk_companion_proto_end(uint8_t transport, uint8_t client) {
  if (!running || core == NULL) return;
  mk_proto_session_end(core, transport, client);
}

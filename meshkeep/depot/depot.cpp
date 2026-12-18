// See depot.h. The core's threading rule holds here: every mk_* call is made
// from the loop task.
#include "depot.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include "blockdev.h"
#include "glue.h"
#include "manager.h"
#include "meshkeep.h"
#include "server.h"
#include "stack.h"

#if defined(MESHKEEP_PROBE)
#error "the depot role carries no probe code"
#endif

#if defined(ESP32)
#include <SPIFFS.h>
#include <bootloader_random.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#elif defined(NRF52_PLATFORM)
#include <CustomLFS.h>
#include <nrf.h>
#include <nrf_sdm.h>
#include <nrf_soc.h>
#include <unistd.h>
using namespace Adafruit_LittleFS_Namespace;
#else
#error "Meshkeep depot: no platform glue for this board"
#endif

// Per board (meshkeep/platformio.ini): a fixed heap budget, the reserve
// MeshCore needs beside it, and a fixed number of store blocks that budget
// holds. Fixed so the geometry the core sees never changes between boots: a
// log that shrank past its head would be lost. Provisional until measured on
// the bench.
#if !defined(MESHKEEP_HEAP_BUDGET) || !defined(MESHKEEP_HEAP_RESERVE) || !defined(MESHKEEP_STORE_BLOCKS)
#error "set MESHKEEP_HEAP_BUDGET, MESHKEEP_HEAP_RESERVE and MESHKEEP_STORE_BLOCKS for this board"
#endif

// DEPOT_RESET in progress: written before the reset is answered, removed
// once the store is wiped. Found at boot, the wipe is finished first.
static const char WIPE_FLAG[] = "/mkwipe";

static mk_core *core;
static bool running;
static char off_reason[96] = "not started";
static mk_storage_ops store;
static uint32_t device_blocks;
static bool fs_ok;
static bool store_ok;
static size_t budget;

// Per channel hash, the last depot state event: 0 running, 1 full, 2 stuck.
static uint8_t chan_state[256];

static uint8_t out_buf[MK_RECORD_MAX];
static uint8_t file_buf[MK_RECORD_MAX + MK_REC_OVERHEAD];

// ---- Time ----

// MeshCore's millis() wraps after 49.7 days; the core takes 64 bits.
static mk_now now_ms() {
  static uint32_t last;
  static uint64_t high;
  uint32_t m = millis();
  if (m < last) high += 1ULL << 32;
  last = m;
  mk_now n;
  n.mono_ms = high | m;
  n.unix_s = 0;  // a depot needs no clock
  return n;
}

// ---- Platform callbacks ----

static void on_random(void *, uint8_t *p, size_t n) {
#if defined(ESP32)
  // esp_fill_random is a true RNG only while RF or the bootloader entropy
  // source is on (meshkeep-spec#228). Depots run no BLE, and WiFi only while
  // the access point is on; the source must not run beside the radio. It
  // holds the SAR ADC, which battery sense also uses, so it is on only for
  // each draw.
  bool rf = mkw_rf_on();
  if (!rf) bootloader_random_enable();
  esp_fill_random(p, n);
  if (!rf) bootloader_random_disable();
#else
  uint8_t sd = 0;
  sd_softdevice_is_enabled(&sd);
  if (sd) {
    while (n > 0) {
      uint8_t avail = 0;
      sd_rand_application_bytes_available_get(&avail);
      if (avail == 0) continue;
      uint8_t k = avail < n ? avail : (uint8_t)n;
      if (sd_rand_application_vector_get(p, k) == NRF_SUCCESS) {
        p += k;
        n -= k;
      }
    }
    return;
  }
  NRF_RNG->CONFIG = RNG_CONFIG_DERCEN_Msk;  // bias correction
  NRF_RNG->TASKS_START = 1;
  while (n > 0) {
    NRF_RNG->EVENTS_VALRDY = 0;
    while (NRF_RNG->EVENTS_VALRDY == 0) {
    }
    *p++ = (uint8_t)NRF_RNG->VALUE;
    n--;
  }
  NRF_RNG->TASKS_STOP = 1;
#endif
}

// What malloc guarantees: 4 bytes on ESP-IDF 4.4, 8 on nRF52's newlib. A
// larger alignment is over-allocated, with the block's start stored just
// below the result.
#if defined(ESP32)
static const size_t MALLOC_ALIGN = 4;
static void *raw_alloc(size_t n) {
  // PSRAM first where the board has it (Heltec V4, T3-S3), else internal.
  return heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
}
#else
static const size_t MALLOC_ALIGN = 8;
static void *raw_alloc(size_t n) {
  return malloc(n);
}
#endif

static void *on_alloc(void *, size_t size, size_t align) {
  if (align <= MALLOC_ALIGN) return raw_alloc(size);
  uint8_t *raw = (uint8_t *)raw_alloc(size + align + sizeof(void *));
  if (raw == NULL) return NULL;
  uintptr_t p = ((uintptr_t)raw + sizeof(void *) + align - 1) & ~(uintptr_t)(align - 1);
  ((void **)p)[-1] = raw;
  return (void *)p;
}

static void on_free(void *, void *p, size_t, size_t align) {
  if (align <= MALLOC_ALIGN) {
    free(p);
  } else if (p != NULL) {
    free(((void **)p)[-1]);
  }
}

static void on_log(void *, uint8_t level, const char *msg, size_t len) {
  if (level <= 3) Serial.printf("meshkeep: %.*s\r\n", (int)len, msg);
}

static void reboot_now() {
  Serial.flush();
#if defined(ESP32)
  esp_restart();
#else
  NVIC_SystemReset();
#endif
  for (;;) {
  }
}

static void on_panic(void *, const char *msg, size_t len) {
  Serial.printf("meshkeep: panic: %.*s\r\n", (int)len, msg);
  reboot_now();
}

// Bytes free on the heap now.
static size_t free_heap() {
#if defined(ESP32)
  return heap_caps_get_free_size(MALLOC_CAP_8BIT);  // PSRAM included where present
#else
  // newlib grows the heap with sbrk up to __HeapLimit.
  extern char __HeapLimit;
  char *top = (char *)sbrk(0);
  return top < &__HeapLimit ? (size_t)(&__HeapLimit - top) : 0;
#endif
}

static mk_heap heap_fig;

// Takes a reading. On nRF52 the largest block is the whole gap above the
// break, and the minimum is the lowest reading seen (taken every loop pass).
static void heap_read() {
  size_t f = free_heap();
#if defined(ESP32)
  mk_heap_note(&heap_fig, f, heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  heap_fig.min_free = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
#else
  mk_heap_note(&heap_fig, f, f);
#endif
}

// ---- Records ----
// Keyed records as files under /mk, two slots each (glue.h). SPIFFS on
// ESP32; on nRF52 a 32 KB LittleFS at 0xE5000, inside upstream's ExtraFS
// region and outside the app (meshkeep/boards/*_mkrecords.ld), never
// InternalFS (core interface, how the fork uses it).

#if defined(ESP32)
static fs::FS &rfs = SPIFFS;
static bool fs_begin() {
  return true;  // the repeater has mounted SPIFFS
}
static bool fs_read(const char *path, uint8_t *buf, size_t cap, size_t *n) {
  if (!rfs.exists(path)) return false;
  fs::File f = rfs.open(path, "r");
  if (!f) return false;
  *n = f.read(buf, cap);
  bool whole = f.available() == 0;
  f.close();
  return whole;
}
static bool fs_write(const char *path, const uint8_t *p, size_t n) {
  fs::File f = rfs.open(path, "w");
  if (!f) return false;
  size_t w = f.write(p, n);
  f.close();
  return w == n;
}
static bool fs_remove(const char *path) {
  return !rfs.exists(path) || rfs.remove(path);
}
// SPIFFS has no directories: list everything and keep record names.
template <typename F> static void fs_each(F fn) {
  fs::File root = rfs.open("/");
  if (!root) return;
  for (fs::File f = root.openNextFile(); f; f = root.openNextFile()) {
    char name[40];
    snprintf(name, sizeof name, "%s", f.name());
    f.close();
    fn(name);
  }
}
#else
static CustomLFS RecordFS(0xE5000, 0x8000, 128);  // 128-byte LittleFS blocks, as upstream's ExtraFS
static bool fs_begin() {
  if (!RecordFS.begin()) return false;
  if (!RecordFS.exists(MK_REC_DIR)) RecordFS.mkdir(MK_REC_DIR);
  return true;
}
static bool fs_read(const char *path, uint8_t *buf, size_t cap, size_t *n) {
  File f = RecordFS.open(path, FILE_O_READ);
  if (!f) return false;
  *n = f.read(buf, cap);
  bool whole = f.available() == 0;
  f.close();
  return whole;
}
static bool fs_write(const char *path, const uint8_t *p, size_t n) {
  RecordFS.remove(path);  // FILE_O_WRITE appends
  File f = RecordFS.open(path, FILE_O_WRITE);
  if (!f) return false;
  size_t w = f.write(p, n);
  f.close();
  return w == n;
}
static bool fs_remove(const char *path) {
  return !RecordFS.exists(path) || RecordFS.remove(path);
}
template <typename F> static void fs_each(F fn) {
  File dir = RecordFS.open(MK_REC_DIR, FILE_O_READ);
  if (!dir) return;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    char name[40];
    snprintf(name, sizeof name, "%s", f.name());
    f.close();
    fn(name);
  }
  dir.close();
}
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
static const int MAX_RECORDS = 32;
static rec_entry recs[MAX_RECORDS];

static rec_entry *rec_find(const uint8_t key[MK_KEY_LEN], bool make) {
  rec_entry *free_slot = NULL;
  for (int i = 0; i < MAX_RECORDS; i++) {
    if (recs[i].used && memcmp(recs[i].key, key, MK_KEY_LEN) == 0) return &recs[i];
    if (!recs[i].used && free_slot == NULL) free_slot = &recs[i];
  }
  if (!make || free_slot == NULL) return NULL;
  memset(free_slot, 0, sizeof *free_slot);
  memcpy(free_slot->key, key, MK_KEY_LEN);
  return free_slot;
}

// Writes or (empty value) deletes one record. True once durable.
static bool rec_put(const uint8_t key[MK_KEY_LEN], const uint8_t *value, size_t len) {
  char path[48];
  rec_entry *e = rec_find(key, len > 0);
  if (len == 0) {
    rec_path(key, 'a', path, sizeof path);
    bool ok = fs_remove(path);
    rec_path(key, 'b', path, sizeof path);
    ok = fs_remove(path) && ok;
    if (ok && e != NULL) e->used = false;
    return ok;
  }
  if (e == NULL) {
    Serial.println("meshkeep: record table full");
    return false;
  }
  char next = e->used && e->slot == 'a' ? 'b' : 'a';
  size_t n = mk_rec_encode(e->used ? e->seq + 1 : 1, key, value, len, file_buf, sizeof file_buf);
  if (n == 0) return false;
  rec_path(key, next, path, sizeof path);
  if (!fs_write(path, file_buf, n)) return false;
  if (e->used) {
    rec_path(key, e->slot, path, sizeof path);
    fs_remove(path);  // the new copy already wins on sequence
  }
  e->seq = e->used ? e->seq + 1 : 1;
  e->slot = next;
  e->used = true;
  return true;
}

// ---- Ceiling copies (microSD) ----
// A card can lose a run of trailing synced records, so the core saves each
// ceiling raise here first, in one keyed record in internal flash
// (depot-store.md, Writing; the record layout is glue.h). The core never
// sees it: class MK_CEIL_CLASS is the firmware's own and is skipped at restore.
#if defined(MESHKEEP_STORE_SD)
static mk_ceiling_ops ceil_ops;

static bool ceil_load(mk_ceil *c) {
  memset(c, 0, sizeof *c);
  uint8_t key[MK_KEY_LEN];
  mk_ceil_key(key);
  rec_entry *e = rec_find(key, false);
  if (e == NULL) return true;
  char path[48];
  rec_path(key, e->slot, path, sizeof path);
  size_t n = 0;
  uint32_t seq;
  uint8_t k[MK_KEY_LEN];
  const uint8_t *v;
  size_t len;
  if (!fs_read(path, file_buf, sizeof file_buf, &n) || !mk_rec_decode(file_buf, n, &seq, k, &v, &len) ||
      !mk_ceil_decode(v, len, c)) {
    Serial.println("meshkeep: ceiling record unreadable");
    memset(c, 0, sizeof *c);
    return false;
  }
  return true;
}

static uint32_t on_ceil_time(void *) {
  mk_ceil c;
  ceil_load(&c);
  return c.time;
}

static uint32_t on_ceil_send(void *, uint8_t slot, uint16_t epoch) {
  mk_ceil c;
  ceil_load(&c);
  return mk_ceil_send(&c, slot, epoch);
}

static int32_t on_ceil_save(void *, uint32_t time_s, uint8_t has_send, uint8_t slot, uint16_t epoch, uint32_t send) {
  mk_ceil c;
  ceil_load(&c);  // an unreadable record starts afresh: the card copy still stands
  int r = mk_ceil_raise(&c, time_s, has_send != 0, slot, epoch, send);
  if (r < 0) return -1;
  if (r == 0) return 0;
  uint8_t v[MK_CEIL_VALUE_MAX], key[MK_KEY_LEN];
  size_t n = mk_ceil_encode(&c, v, sizeof v);
  mk_ceil_key(key);
  return n > 0 && rec_put(key, v, n) ? 0 : -1;
}
#endif

// Loads every record file into the table, newest copy of each key.
static void rec_load() {
  memset(recs, 0, sizeof recs);
  fs_each([](const char *name) {
    if (mk_rec_name_class(name) < 0) return;
    char path[48];
    snprintf(path, sizeof path, "%s/%s", MK_REC_DIR, name);
    size_t n = 0;
    uint32_t seq;
    uint8_t key[MK_KEY_LEN];
    const uint8_t *v;
    size_t len;
    if (!fs_read(path, file_buf, sizeof file_buf, &n) || !mk_rec_decode(file_buf, n, &seq, key, &v, &len)) {
      Serial.printf("meshkeep: dropping damaged record %s\r\n", name);
      fs_remove(path);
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
  });
}

// Gives every current record to the core, before mk_start.
static void rec_restore() {
  char path[48];
  for (int i = 0; i < MAX_RECORDS; i++) {
    if (!recs[i].used) continue;
    rec_path(recs[i].key, recs[i].slot, path, sizeof path);
    size_t n = 0;
    uint32_t seq;
    uint8_t key[MK_KEY_LEN];
    const uint8_t *v;
    size_t len;
    if (!fs_read(path, file_buf, sizeof file_buf, &n) || !mk_rec_decode(file_buf, n, &seq, key, &v, &len)) continue;
    if (key[0] == MK_CEIL_CLASS) continue;  // the firmware's own, not the core's
    int32_t r = mk_restore(core, key, v, len);
    // A newer record is kept for the firmware that wrote it; mk_start then
    // refuses and says so.
    if (r != MK_OK) Serial.printf("meshkeep: record class %u not restored (%ld)\r\n", key[0], (long)r);
  }
}

// DEPOT_RESET: records of classes 4 to 7 and the ceiling copies go, member records stay.
static bool rec_wipe() {
  bool ok = true;
  for (int i = 0; i < MAX_RECORDS; i++) {
    if (recs[i].used && ((recs[i].key[0] >= 4 && recs[i].key[0] <= 7) || recs[i].key[0] == MK_CEIL_CLASS)) ok = rec_put(recs[i].key, NULL, 0) && ok;
  }
  // Strays the table did not hold, such as an older slot.
  fs_each([](const char *name) {
    int cls = mk_rec_name_class(name);
    if ((cls < 4 || cls > 7) && cls != MK_CEIL_CLASS) return;
    char path[48];
    snprintf(path, sizeof path, "%s/%s", MK_REC_DIR, name);
    fs_remove(path);
  });
  return ok;
}

// ---- Outputs and replies ----

static void on_event(const uint8_t *ev, size_t len) {
  if (len < 2 || ev[0] != MK_FORMAT) return;
  switch (ev[1]) {
    case MK_EV_DEPOT_STATE:
      if (len >= 4) chan_state[ev[2]] = ev[3];
      break;
    case MK_EV_STORAGE_FAULT:
      Serial.println("meshkeep: storage fault");
      break;
    case MK_EV_STORAGE_RECOVERED:
      Serial.println("meshkeep: storage recovered");
      break;
    default:
      break;
  }
}

static void drain_outputs() {
  for (;;) {
    uint8_t kind = 0, key[MK_KEY_LEN];
    size_t len = 0;
    int32_t r = mk_poll_output(core, &kind, key, out_buf, sizeof out_buf, &len);
    if (r <= 0) {
      if (r < 0) Serial.printf("meshkeep: output %ld\r\n", (long)r);
      return;
    }
    if (kind == MK_OUT_PERSIST) {
      bool ok = rec_put(key, out_buf, len);
      if (!ok) Serial.printf("meshkeep: record class %u not written\r\n", key[0]);
      mk_persist_done(core, now_ms(), ok);
    } else if (kind == MK_OUT_EVENT) {
      on_event(out_buf, len);
    }
  }
}

static void send_frame(const uint8_t *frame, size_t len) {
  uint8_t hdr[3] = {'>', (uint8_t)len, (uint8_t)(len >> 8)};
  Serial.write(hdr, sizeof hdr);
  Serial.write(frame, len);
}

// The store and records of the depot role, and the flag.
static bool finish_wipe() {
  bool ok = rec_wipe();
  if (store_ok) {
    ok = mk_blockdev_wipe() == 0 && ok;
  } else {
    ok = false;  // the flag stays until the device is back
  }
  if (ok) fs_remove(WIPE_FLAG);
  return ok;
}

// DEPOT_RESET: the flag and the record deletions are durable before the
// answer; the bulk erase follows, and a power cut during it is finished at
// the next boot. Without the flag nothing would finish it, so then the erase
// comes first and the answer after, and if that fails too the answer is
// 0x87 (MK_ERR_STORAGE), not OK.
static void wipe_and_reboot(const uint8_t *frame, size_t len) {
  static const uint8_t flag = 1;
  bool flagged = fs_ok && fs_write(WIPE_FLAG, &flag, 1);
  rec_wipe();
  bool done = false;
  uint8_t answer[MK_PROTO_FRAME_MAX];
  if (len > sizeof answer) len = sizeof answer;
  memcpy(answer, frame, len);
  if (!flagged) {
    Serial.println("meshkeep: reset flag not written, wiping before the answer");
    done = finish_wipe();
    // Neither the flag nor the erase: say so instead of OK (status byte of
    // RESP_CODE_MESHKEEP || op || tag || status).
    if (!done && len >= 4) answer[3] = 0x80 + (uint8_t)(-MK_ERR_STORAGE);
  }
  send_frame(answer, len);
  Serial.flush();
  if (flagged) done = finish_wipe();
  if (!done) Serial.println(flagged ? "meshkeep: reset incomplete, finishing at boot" : "meshkeep: reset incomplete");
  delay(100);
  reboot_now();
}

static void drain_replies() {
  static uint8_t frame[MK_PROTO_FRAME_MAX];
  for (;;) {
    uint8_t transport = 0, client = 0, flags = 0;
    size_t len = 0;
    int32_t r = mk_proto_poll(core, now_ms(), &transport, &client, frame, sizeof frame, &len, &flags);
    if (r <= 0) return;
    if (flags & MK_PROTO_WIPE) wipe_and_reboot(frame, len);  // does not return
    if (transport == MK_TRANSPORT_SERIAL && client == 0) {
      send_frame(frame, len);
    } else if (transport == MK_TRANSPORT_OWN_AP || transport == MK_TRANSPORT_STATION) {
      mkweb_send(transport, client, frame, len);  // dropped if that WebSocket has gone
    }
  }
}

// ---- Entry points ----

static bool start_core(const uint8_t own_prefix[4]) {
  char why[96];
  fs_ok = fs_begin();
  if (!fs_ok) {
    snprintf(off_reason, sizeof off_reason, "record file system did not mount");
    return false;
  }
  rec_load();
  store_ok = mk_blockdev_open(&store, why, sizeof why);
  size_t flag_len = 0;
  uint8_t flag_byte;
  if (fs_read(WIPE_FLAG, &flag_byte, 1, &flag_len)) {
    Serial.println("meshkeep: finishing a depot reset");
    if (!finish_wipe()) {
      snprintf(off_reason, sizeof off_reason, "depot reset could not finish");
      return false;
    }
  }
  if (!store_ok) {
    snprintf(off_reason, sizeof off_reason, "store: %s", why);
    return false;
  }
  device_blocks = store.block_count;
  // The core refuses a device whose worst-case index exceeds half its
  // budget (glue.h); the fixed block count is checked against it here.
  budget = MESHKEEP_HEAP_BUDGET;
  if (MESHKEEP_STORE_BLOCKS > device_blocks ||
      mk_blocks_within(store.block_size, store.prog_size, MESHKEEP_STORE_BLOCKS, budget) < MESHKEEP_STORE_BLOCKS) {
    snprintf(off_reason, sizeof off_reason, "store geometry does not fit this build (%lu blocks)",
             (unsigned long)device_blocks);
    return false;
  }
  // WiFi is not counted: the depot never stays off for it. The access point
  // keeps its own floor and does not start without room (meshkeep/wifi).
  heap_read();
  heap_fig.start_free = heap_fig.free_now;
  size_t avail = heap_fig.free_now;
  if (avail < budget + MESHKEEP_HEAP_RESERVE) {
    snprintf(off_reason, sizeof off_reason, "heap too small: %u free, %u needed", (unsigned)avail,
             (unsigned)(budget + MESHKEEP_HEAP_RESERVE));
    return false;
  }
  store.block_count = MESHKEEP_STORE_BLOCKS;
  mk_platform p;
  memset(&p, 0, sizeof p);
  p.size = sizeof p;
  p.random = on_random;
  p.alloc = on_alloc;
  p.free = on_free;
  p.log = on_log;
  p.panic = on_panic;
  p.heap_budget = budget;
  p.store = &store;
  memcpy(p.own_prefix, own_prefix, 4);
  p.features = 0;  // no ESP-NOW in this build
#if defined(MESHKEEP_STORE_SD)
  // A card may lose trailing synced records: keep the ceilings in flash too.
  ceil_ops.time = on_ceil_time;
  ceil_ops.send = on_ceil_send;
  ceil_ops.save = on_ceil_save;
  p.ceiling = &ceil_ops;
#endif
  int32_t r = mk_init(MK_ABI_MAJOR, MK_ABI_MINOR, &p, &core);
  if (r != MK_OK) {
    snprintf(off_reason, sizeof off_reason, "core init failed (%ld)", (long)r);
    return false;
  }
  rec_restore();
  r = mk_start(core, now_ms());
  if (r != MK_OK) {
    snprintf(off_reason, sizeof off_reason,
             r == MK_ERR_VERSION ? "records from a newer firmware (%ld)" : "core start failed (%ld)", (long)r);
    return false;
  }
  return true;
}

void mk_depot_begin(const uint8_t own_prefix[4]) {
#if defined(ESP32)
  // Entropy before the core draws its first key (meshkeep-spec#228);
  // on_random also turns it on around every later draw.
  bootloader_random_enable();
#endif
  mk_heap_init(&heap_fig);
  running = start_core(own_prefix);
#if defined(ESP32)
  bootloader_random_disable();
#endif
  if (!running) {
    char sb[24];
    mk_heap_start(&heap_fig, sb, sizeof sb);
    Serial.printf("meshkeep: depot off: %s, free at start %s\r\n", off_reason, sb);
    return;
  }
  drain_outputs();
  char sb[24];
  mk_heap_start(&heap_fig, sb, sizeof sb);
  Serial.printf("meshkeep: depot on, %s, %lu of %lu blocks, heap budget %lu, free at start %s\r\n",
                mk_blockdev_describe(), (unsigned long)store.block_count, (unsigned long)device_blocks,
                (unsigned long)budget, sb);
}

void mk_depot_loop() {
#if !defined(ESP32)
  heap_read();  // the nRF52 minimum is the lowest reading
#endif
  if (!running) return;
  mk_now n = now_ms();
  // Ticking early is harmless; ticking every pass keeps due work prompt.
  if (mk_next_deadline(core) <= n.mono_ms) mk_tick(core, n);
  drain_outputs();
  drain_replies();
}

void mk_depot_rx(const uint8_t *raw, int len, float snr, float rssi) {
  if (!running || len <= 0) return;
  // A stored packet is appended and synced inside this call (durable before
  // it is announced); events and record writes wait for the loop.
  mk_rx(core, now_ms(), raw, (size_t)len, (int8_t)(snr * 4.0f), (int16_t)rssi);
}

int mk_depot_poll_tx(uint8_t *buf, size_t cap, size_t *len, uint8_t *tx_class) {
  if (!running) return 0;
  mk_now n = now_ms();
  if (mk_next_deadline(core) <= n.mono_ms) mk_tick(core, n);
  drain_outputs();
  int32_t r = mk_poll_tx(core, n, buf, cap, len, tx_class);
  if (r < 0) Serial.printf("meshkeep: transmit %ld\r\n", (long)r);
  return r == 1 ? 1 : 0;
}

// A stopped depot (store or core failed) still takes DEPOT_RESET over USB,
// the recovery the spec names; every other Meshkeep op is UNKNOWN_OP, as on
// a radio without the depot role. No session is needed: the core that keeps
// sessions is not running, and DEPOT_RESET asks no password.
static const uint8_t CMD_MESHKEEP = 0xD0;
static const uint8_t RESP_CODE_MESHKEEP = 0x50;
static const uint8_t OP_DEPOT_RESET = 0x0B;
enum { ST_OK = 0, ST_BAD_FRAME = 4, ST_UNKNOWN_OP = 5 };

static void stopped_frame(const uint8_t *frame, size_t len) {
  uint8_t resp[4] = {RESP_CODE_MESHKEEP, len > 1 ? frame[1] : (uint8_t)0, len > 2 ? frame[2] : (uint8_t)0,
                     ST_UNKNOWN_OP};
  if (len < 3) {
    resp[3] = ST_BAD_FRAME;
  } else if (frame[1] == OP_DEPOT_RESET) {
    if (len != 7 || memcmp(frame + 3, "WIPE", 4) != 0) {
      resp[3] = ST_BAD_FRAME;
    } else {
      resp[3] = ST_OK;
      wipe_and_reboot(resp, sizeof resp);  // does not return
    }
  }
  send_frame(resp, sizeof resp);
}

void mk_depot_frame(const uint8_t *frame, size_t len) {
  if (!running && len > 0 && frame[0] == CMD_MESHKEEP) {
    stopped_frame(frame, len);
    return;
  }
  int32_t r = running ? mk_proto_rx(core, now_ms(), MK_TRANSPORT_SERIAL, 0, frame, len) : 0;
  if (r == 1) {
    drain_outputs();
    drain_replies();
    return;
  }
  // A stock frame, or no depot: as a stock radio answers an unknown command.
  static const uint8_t err[2] = {1 /* RESP_CODE_ERR */, 1 /* ERR_CODE_UNSUPPORTED_CMD */};
  send_frame(err, sizeof err);
}

uint8_t mk_depot_wifi_channel() {
  uint8_t espnow = 0, channel = 0;
  if (running) mk_depot_settings_read(core, &espnow, &channel);
  return channel >= 1 && channel <= 13 ? channel : 1;
}

// The /mk WebSocket. A stopped depot answers Meshkeep ops UNKNOWN_OP here:
// DEPOT_RESET without a password is for USB only.
static void web_frame(uint8_t transport, uint8_t client, const uint8_t *frame, size_t len) {
  if (len == 0) return;
  int32_t r = running ? mk_proto_rx(core, now_ms(), transport, client, frame, len) : 0;
  if (r == 1) {
    drain_outputs();
    drain_replies();
    return;
  }
  if (!running && frame[0] == CMD_MESHKEEP) {
    uint8_t resp[4] = {RESP_CODE_MESHKEEP, len > 1 ? frame[1] : (uint8_t)0, len > 2 ? frame[2] : (uint8_t)0,
                       (uint8_t)(len < 3 ? ST_BAD_FRAME : ST_UNKNOWN_OP)};
    mkweb_send(transport, client, resp, sizeof resp);
    return;
  }
  static const uint8_t err[2] = {1 /* RESP_CODE_ERR */, 1 /* ERR_CODE_UNSUPPORTED_CMD */};
  mkweb_send(transport, client, err, sizeof err);
}

static void web_end(uint8_t transport, uint8_t client) {
  if (running) mk_proto_session_end(core, transport, client);
}

static const mkweb_core web_core = {web_frame, web_end};

const mkweb_core *mk_depot_web() {
  return &web_core;
}

void mk_depot_session_end() {
  if (running) mk_proto_session_end(core, MK_TRANSPORT_SERIAL, 0);
}

static const char *state_name(uint8_t s) {
  switch (s) {
    case 0: return "running";
    case 1: return "full";
    case 2: return "stuck";
    default: return "unknown";
  }
}

bool mk_depot_command(const char *line) {
  if (strncmp(line, "meshkeep", 8) != 0 || (line[8] != 0 && line[8] != ' ')) return false;
  const char *arg = line + 8;
  while (*arg == ' ') arg++;
  if (strcmp(arg, "status") != 0) {
    Serial.println("  -> usage: meshkeep status");
    return true;
  }
  heap_read();
  char hb[96];
  mk_heap_format(&heap_fig, hb, sizeof hb);
  char sb[64];
  snprintf(sb, sizeof sb, "loop stack %lu bytes, %lu never used", (unsigned long)mk_loop_stack_size(),
           (unsigned long)mk_loop_stack_free());
  if (!running) {
    Serial.printf("  -> depot off: %s\r\n  -> %s\r\n  -> %s\r\n", off_reason, hb, sb);
    return true;
  }
  mk_status st;
  memset(&st, 0, sizeof st);
  st.size = sizeof st;
  mk_status_read(core, &st);
  Serial.printf("  -> store %s, %lu of %lu KB used, %s, running %lus, heap %lu of %lu\r\n", mk_blockdev_describe(),
                (unsigned long)(st.store_used / 1024), (unsigned long)(st.store_bytes / 1024),
                state_name(st.store_state), (unsigned long)st.running_s, (unsigned long)st.heap_used,
                (unsigned long)st.heap_budget);
  Serial.printf("  -> %s\r\n  -> %s\r\n", hb, sb);
  mk_depot_channel ch;
  uint8_t i = 0;
  for (; mk_depot_channel_read(core, i, &ch) == 1; i++) {
    unsigned long age = ch.held_packets > 0 && st.running_s >= ch.oldest_held_s ? st.running_s - ch.oldest_held_s : 0;
    Serial.printf("  -> channel %02X depot %02X%02X%02X%02X epoch %04X held %lu oldest %lus %s\r\n", ch.channel_hash,
                  ch.depot_id[0], ch.depot_id[1], ch.depot_id[2], ch.depot_id[3], ch.store_epoch,
                  (unsigned long)ch.held_packets, age, state_name(chan_state[ch.channel_hash]));
  }
  if (i == 0) Serial.println("  -> no channels");
  return true;
}

// See depot.h. The core's threading rule holds here: every mk_* call is made
// from the loop task.
#include "depot.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include "blockdev.h"
#include "glue.h"
#include "meshkeep.h"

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

// Heap: the budget is what is free when the depot starts, less a reserve for
// MeshCore, capped per board (meshkeep/platformio.ini). Provisional until
// measured on the bench.
#ifndef MESHKEEP_HEAP_CAP
#error "set MESHKEEP_HEAP_CAP for this board"
#endif
#ifndef MESHKEEP_HEAP_RESERVE
#error "set MESHKEEP_HEAP_RESERVE for this board"
#endif

// The smallest store worth starting: below this the heap is too small.
static const uint32_t MIN_BLOCKS = 8;

static mk_core *core;
static bool running;
static char off_reason[96] = "not started";
static mk_storage_ops store;
static uint32_t device_blocks;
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
  // source is on, and depots run no WiFi or BLE (meshkeep-spec#228). The
  // source holds the SAR ADC, which battery sense also uses, so it is on
  // only for each draw.
  bootloader_random_enable();
  esp_fill_random(p, n);
  bootloader_random_disable();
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
    int32_t r = mk_restore(core, key, v, len);
    // A newer record is kept for the firmware that wrote it; mk_start then
    // refuses and says so.
    if (r != MK_OK) Serial.printf("meshkeep: record class %u not restored (%ld)\r\n", key[0], (long)r);
  }
}

// DEPOT_RESET: records of classes 4 to 7 go, member records stay.
static bool rec_wipe() {
  bool ok = true;
  for (int i = 0; i < MAX_RECORDS; i++) {
    if (recs[i].used && recs[i].key[0] >= 4 && recs[i].key[0] <= 7) ok = rec_put(recs[i].key, NULL, 0) && ok;
  }
  // Strays the table did not hold, such as an older slot.
  fs_each([](const char *name) {
    int cls = mk_rec_name_class(name);
    if (cls < 4 || cls > 7) return;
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

static void wipe_and_reboot(const uint8_t *frame, size_t len) {
  bool ok = rec_wipe();
  ok = mk_blockdev_wipe(&store, device_blocks) == 0 && ok;
  if (!ok) Serial.println("meshkeep: reset incomplete, rebooting");
  send_frame(frame, len);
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
    if (transport == MK_TRANSPORT_SERIAL && client == 0) send_frame(frame, len);
  }
}

// ---- Entry points ----

static bool start_core(const uint8_t own_prefix[4]) {
  char why[96];
  if (!fs_begin()) {
    snprintf(off_reason, sizeof off_reason, "record file system did not mount");
    return false;
  }
  if (!mk_blockdev_open(&store, why, sizeof why)) {
    snprintf(off_reason, sizeof off_reason, "store: %s", why);
    return false;
  }
  device_blocks = store.block_count;
  size_t avail = free_heap();
  budget = avail > MESHKEEP_HEAP_RESERVE ? avail - MESHKEEP_HEAP_RESERVE : 0;
  if (budget > MESHKEEP_HEAP_CAP) budget = MESHKEEP_HEAP_CAP;
  // The core refuses a device whose worst-case index outgrows the budget;
  // present only the blocks it allows (glue.h).
  store.block_count = mk_blocks_within(store.block_size, store.prog_size, device_blocks, budget);
  if (store.block_count < MIN_BLOCKS) {
    snprintf(off_reason, sizeof off_reason, "heap too small for a store (%u bytes free)", (unsigned)avail);
    return false;
  }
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
  int32_t r = mk_init(MK_ABI_MAJOR, MK_ABI_MINOR, &p, &core);
  if (r != MK_OK) {
    snprintf(off_reason, sizeof off_reason, "core init failed (%ld)", (long)r);
    return false;
  }
  rec_load();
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
  running = start_core(own_prefix);
#if defined(ESP32)
  bootloader_random_disable();
#endif
  if (!running) {
    Serial.printf("meshkeep: depot off: %s\r\n", off_reason);
    return;
  }
  drain_outputs();
  Serial.printf("meshkeep: depot on, %s, %lu of %lu blocks, heap budget %lu\r\n", mk_blockdev_describe(),
                (unsigned long)store.block_count, (unsigned long)device_blocks, (unsigned long)budget);
}

void mk_depot_loop() {
  if (!running) return;
  mk_now n = now_ms();
  // Ticking early is harmless; ticking every pass keeps due work prompt.
  if (mk_next_deadline(core) <= n.mono_ms) mk_tick(core, n);
  drain_outputs();
  drain_replies();
}

void mk_depot_rx(const uint8_t *raw, int len, float snr, float rssi) {
  if (!running || len <= 0) return;
  mk_rx(core, now_ms(), raw, (size_t)len, (int8_t)(snr * 4.0f), (int16_t)rssi);
  // Outputs and flash writes wait for the loop, outside the receive path.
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

void mk_depot_frame(const uint8_t *frame, size_t len) {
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
  if (!running) {
    Serial.printf("  -> depot off: %s\r\n", off_reason);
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

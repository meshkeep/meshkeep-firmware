// The "mkjournal" data partition as a NOR device for the core's journal. 4 KB
// blocks (the erase unit). Program unit 1: the partition is not flagged
// encrypted, so writes are plain, at any alignment, even with flash
// encryption on; the unit never depends on that setting, which would change
// the journal's geometry under it. Partition writes are complete on return,
// so sync does nothing.
#if defined(ESP32)

#include <esp_partition.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <stdio.h>

#include "journal_flash.h"

static const uint32_t BLOCK = 4096;
static const esp_partition_t *part;

static int32_t jf_read(void *, uint32_t block, uint32_t off, uint8_t *buf, size_t len) {
  return esp_partition_read(part, (size_t)block * BLOCK + off, buf, len) == ESP_OK ? 0 : -1;
}

static int32_t jf_prog(void *, uint32_t block, uint32_t off, const uint8_t *data, size_t len) {
  return esp_partition_write(part, (size_t)block * BLOCK + off, data, len) == ESP_OK ? 0 : -1;
}

static int32_t jf_erase(void *, uint32_t block) {
  return esp_partition_erase_range(part, (size_t)block * BLOCK, BLOCK) == ESP_OK ? 0 : -1;
}

static int32_t jf_sync(void *) {
  return 0;
}

// The "journal reset pending" flag (ABI 0.11): one NVS u8, outside the journal
// partition and outside SPIFFS, so a single atomic key write survives a cut at
// any point and the panic guard's move of /mk cannot take it. The core sets it
// before a reset erases anything, clears it after the new header is synced, and
// reruns the reset at boot while it is set. A failed read counts as set and a
// failed set runs the reset without the flag; the core logs both.
static const char *NVS_NS = "mkjournal";
static const char *NVS_KEY = "reset";

static bool jf_nvs_init() {
  return nvs_flash_init() == ESP_OK;  // a no-op once the Arduino core has done it
}

// A read opens the namespace read-only and takes a missing namespace or key
// as clear, so a full NVS (which cannot create the namespace) is not an error
// until a write is needed.
static int32_t jf_reset_pending(void *) {
  if (!jf_nvs_init()) return -1;
  nvs_handle_t h;
  esp_err_t e = nvs_open(NVS_NS, NVS_READONLY, &h);
  if (e == ESP_ERR_NVS_NOT_FOUND) return 0;
  if (e != ESP_OK) return -1;
  uint8_t v = 0;
  e = nvs_get_u8(h, NVS_KEY, &v);
  nvs_close(h);
  if (e == ESP_ERR_NVS_NOT_FOUND) return 0;
  if (e != ESP_OK) return -1;
  return v != 0 ? 1 : 0;
}

static int32_t jf_set_reset_pending(void *, uint8_t on) {
  if (!jf_nvs_init()) return -1;
  nvs_handle_t h;
  if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return -1;
  esp_err_t e = nvs_set_u8(h, NVS_KEY, on ? 1 : 0);
  if (e == ESP_OK) e = nvs_commit(h);
  nvs_close(h);
  return e == ESP_OK ? 0 : -1;
}

bool mk_journal_flash_open(mk_journal_nor_ops *ops, char *why, size_t why_len) {
  part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "mkjournal");
  if (part == NULL) {
    snprintf(why, why_len, "no mkjournal partition: flash the full image");
    return false;
  }
  if (part->size < 4 * BLOCK || part->address % BLOCK != 0) {
    snprintf(why, why_len, "mkjournal partition is too small or unaligned");
    return false;
  }
  ops->ctx = NULL;
  ops->block_size = BLOCK;
  ops->prog_size = 1;
  ops->first_block = 0;
  ops->blocks = part->size / BLOCK;
  ops->read = jf_read;
  ops->prog = jf_prog;
  ops->erase = jf_erase;
  ops->sync = jf_sync;
  ops->blank = NULL;  // NOR: the core reads and looks for 0xFF
  ops->reset_pending = jf_reset_pending;
  ops->set_reset_pending = jf_set_reset_pending;
  return true;
}

uint32_t mk_journal_flash_bytes(void) {
  return part == NULL ? 0 : (uint32_t)part->size;
}

#endif

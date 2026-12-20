// The "mkjournal" data partition as a NOR device for the core's journal. 4 KB
// blocks (the erase unit). Program unit 1: the partition is not flagged
// encrypted, so writes are plain even with flash encryption on; with
// encryption on the unit is 16 anyway, which costs only padding. Partition
// writes are complete on return, so sync does nothing.
#if defined(ESP32)

#include <esp_flash_encrypt.h>
#include <esp_partition.h>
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
  ops->prog_size = esp_flash_encryption_enabled() ? 16 : 1;
  ops->first_block = 0;
  ops->blocks = part->size / BLOCK;
  ops->read = jf_read;
  ops->prog = jf_prog;
  ops->erase = jf_erase;
  ops->sync = jf_sync;
  ops->blank = NULL;  // NOR: the core reads and looks for 0xFF
  return true;
}

uint32_t mk_journal_flash_bytes(void) {
  return part == NULL ? 0 : (uint32_t)part->size;
}

int32_t mk_journal_flash_wipe(void) {
  if (part == NULL) return -1;
  return esp_partition_erase_range(part, 0, part->size) == ESP_OK ? 0 : -1;
}

#endif

// ESP32-S3 flash: the "mkstore" data partition of meshkeep/partitions/8mb.csv
// and 16mb.csv, through the partition API. 4 KB blocks (the erase unit),
// program unit 4 (the partition is not flagged encrypted, so writes are plain
// even with flash encryption on). Partition writes are complete on return, so
// sync does nothing.
#if defined(MESHKEEP_STORE_FLASH)

#if !defined(ESP32)
#error "MESHKEEP_STORE_FLASH is for ESP32 boards"
#endif

#include <esp_partition.h>
#include <stdio.h>

#include "blockdev.h"

static const uint32_t BLOCK = 4096;
static const esp_partition_t *part;
static char desc[40];

static int32_t fl_read(void *, uint32_t block, uint32_t off, uint8_t *buf, size_t len) {
  return esp_partition_read(part, (size_t)block * BLOCK + off, buf, len) == ESP_OK ? 0 : -1;
}

static int32_t fl_prog(void *, uint32_t block, uint32_t off, const uint8_t *data, size_t len) {
  return esp_partition_write(part, (size_t)block * BLOCK + off, data, len) == ESP_OK ? 0 : -1;
}

static int32_t fl_erase(void *, uint32_t block) {
  return esp_partition_erase_range(part, (size_t)block * BLOCK, BLOCK) == ESP_OK ? 0 : -1;
}

static int32_t fl_sync(void *) {
  return 0;
}

bool mk_blockdev_open(mk_storage_ops *ops, char *why, size_t why_len) {
  part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "mkstore");
  if (part == NULL) {
    snprintf(why, why_len, "no mkstore partition: flash with a Meshkeep partition table");
    return false;
  }
  if (part->size < 8 * BLOCK || part->address % BLOCK != 0) {
    snprintf(why, why_len, "mkstore partition is too small or unaligned");
    return false;
  }
  ops->ctx = NULL;
  ops->block_size = BLOCK;
  ops->block_count = part->size / BLOCK;
  ops->prog_size = 4;
  ops->read = fl_read;
  ops->prog = fl_prog;
  ops->erase = fl_erase;
  ops->sync = fl_sync;
  ops->blank = NULL;  // NOR: the core reads and looks for 0xFF
  snprintf(desc, sizeof desc, "flash mkstore %u KB", (unsigned)(part->size / 1024));
  return true;
}

int32_t mk_blockdev_wipe(void) {
  if (part == NULL) return -1;
  return esp_partition_erase_range(part, 0, part->size) == ESP_OK ? 0 : -1;
}

const char *mk_blockdev_describe(void) {
  return desc;
}

#endif

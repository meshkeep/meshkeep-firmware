// What every adapter shares: the wipe.
#include "blockdev.h"

#include <string.h>

int32_t mk_blockdev_wipe(const mk_storage_ops *ops, uint32_t blocks) {
  if (ops == NULL || ops->prog == NULL || ops->erase == NULL || ops->sync == NULL) return -1;
  if (blocks > ops->block_count) blocks = ops->block_count;
  if (ops->blank == NULL) {
    // NOR flash: erase is real.
    for (uint32_t b = 0; b < blocks; b++) {
      if (ops->erase(ops->ctx, b) != 0) return -1;
    }
    return ops->sync(ops->ctx);
  }
  // A card: erase does nothing, so overwrite each segment header. A segment
  // whose header fails its magic and CRC is not part of any log.
  static uint8_t ff[512];
  if (ops->prog_size > sizeof ff) return -1;
  memset(ff, 0xFF, sizeof ff);
  for (uint32_t b = 0; b < blocks; b++) {
    if (ops->prog(ops->ctx, b, 0, ff, ops->prog_size) != 0) return -1;
  }
  return ops->sync(ops->ctx);
}

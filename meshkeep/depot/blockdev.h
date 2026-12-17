/* The depot store's block device (spec depot-store.md, platform interface),
 * handed to the core as mk_storage_ops. One adapter per board, chosen by a
 * build flag:
 *
 *   MESHKEEP_STORE_FLASH  ESP32-S3 data partition "mkstore" (Heltec V3, V4)
 *   MESHKEEP_STORE_QSPI   nRF52840 external NOR over QSPI (RAK4631 with
 *                         RAK15001, T1000-E)
 *   MESHKEEP_STORE_SD     MESHKEEP.STO on a FAT microSD card (LilyGo T3-S3,
 *                         T-Beam Supreme)
 *
 * Every call comes from the loop task. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "meshkeep.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opens the device and fills `ops` with its geometry and callbacks. On
 * failure returns false and writes a one-line reason to `why`. */
bool mk_blockdev_open(mk_storage_ops *ops, char *why, size_t why_len);

/* One line naming the device, such as "flash mkstore 3072 KB". */
const char *mk_blockdev_describe(void);

/* Makes the whole device, not just the blocks presented to the core,
 * unreadable as segments, durably and in bulk: one partition erase, a QSPI
 * chip erase, or 0xFF over each block's header on a card (where erase is a
 * no-op). For DEPOT_RESET. Call after mk_blockdev_open. 0 or negative. */
int32_t mk_blockdev_wipe(void);

#ifdef __cplusplus
}
#endif

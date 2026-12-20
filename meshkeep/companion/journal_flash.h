// The ESP32 companion's event journal device: the "mkjournal" data partition
// of meshkeep/partitions/companion-*.csv, handed to the core as
// mk_journal_nor_ops (ADR 0039). Every call comes from the loop task.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "meshkeep.h"

#ifdef __cplusplus
extern "C" {
#endif

// Finds the partition and fills `ops`. On failure returns false and writes a
// one-line reason to `why`.
bool mk_journal_flash_open(mk_journal_nor_ops *ops, char *why, size_t why_len);

// Bytes in the partition, after a successful open.
uint32_t mk_journal_flash_bytes(void);

// Erases the whole partition and nothing else. 0 or negative.
int32_t mk_journal_flash_wipe(void);

#ifdef __cplusplus
}
#endif

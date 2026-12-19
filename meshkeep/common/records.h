// Keyed records as two-slot files over a small filesystem interface
// (meshkeep/depot/glue.h has the file codec). The table holds at most
// MESHKEEP_RECORDS_MAX records; depots build with 32.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "meshkeep.h"

#ifndef MESHKEEP_RECORDS_MAX
#define MESHKEEP_RECORDS_MAX 32
#endif

// The filesystem the records live on. Paths are absolute ("/mk/...").
struct mk_record_fs {
  void *ctx;
  bool (*begin)(void *ctx);
  bool (*read)(void *ctx, const char *path, uint8_t *buf, size_t cap, size_t *n);
  bool (*write)(void *ctx, const char *path, const uint8_t *p, size_t n);
  bool (*remove)(void *ctx, const char *path);
  void (*each)(void *ctx, void (*fn)(void *fn_ctx, const char *name), void *fn_ctx);
};

// Mounts the filesystem and clears the table. False if begin fails.
bool mk_records_begin(const mk_record_fs *fs);

// Loads every record file into the table, newest copy of each key.
void mk_records_load();

// Writes or (empty value) deletes one record. True once durable.
bool mk_records_put(const uint8_t key[MK_KEY_LEN], const uint8_t *value, size_t len);

// The current value of a record in the module's buffer: 1 and the value,
// 0 if absent, -1 if unreadable.
int mk_records_get(const uint8_t key[MK_KEY_LEN], const uint8_t **value, size_t *len);

// Calls fn for every current record, in table order. Stops if fn returns false.
void mk_records_each(bool (*fn)(void *ctx, const uint8_t key[MK_KEY_LEN], const uint8_t *value, size_t len),
                     void *ctx);

// Deletes the records whose class matches and any stray files of those
// classes. True if every deletion succeeded.
bool mk_records_wipe(bool (*match_class)(uint8_t cls));

#ifdef MK_PLATFORM_HOST
// Host test hook: alignment of the module's record buffer.
size_t mk_records_buf_align();
#endif

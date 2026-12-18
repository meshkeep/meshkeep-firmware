// Shared platform glue for Meshkeep firmware roles (depot, companion):
// hardware random, aligned allocator with realloc, logging, panic and
// reboot, 64-bit monotonic time from millis(), and heap figures.
#pragma once

#include <stddef.h>
#include <stdint.h>

// ---- Time ----
// Monotonic milliseconds from millis(), extended to 64 bits across its
// 49.7-day wrap.
uint64_t mk_platform_mono_ms();

// ---- Platform callbacks for mk_platform ----
void mk_platform_random(void *ctx, uint8_t *p, size_t n);
void *mk_platform_alloc(void *ctx, size_t size, size_t align);
void *mk_platform_realloc(void *ctx, void *p, size_t old_size, size_t align, size_t new_size);
void mk_platform_free(void *ctx, void *p, size_t size, size_t align);
void mk_platform_log(void *ctx, uint8_t level, const char *msg, size_t len);
void mk_platform_panic(void *ctx, const char *msg, size_t len);

// Resets the board; does not return.
void mk_platform_reboot();

// ESP32 entropy source around mk_init (meshkeep-spec#228); no-op elsewhere.
void mk_platform_entropy_begin();
void mk_platform_entropy_end();

// ---- Heap figures ----
// What `meshkeep status` and the boot line print. `min_free` starts at
// SIZE_MAX and falls to the lowest figure noted. On ESP32 the platform keeps
// its own minimum and it is passed through; on nRF52 the firmware notes the
// free figure each loop pass, so the minimum is the lowest sample.
typedef struct {
  size_t free_now;
  size_t largest;
  size_t min_free;
  size_t start_free;  // free heap the start check saw; SIZE_MAX if it never ran
} mk_heap;

void mk_heap_init(mk_heap *h);
void mk_heap_note(mk_heap *h, size_t free_now, size_t largest);
// "5000" or "not checked".
int mk_heap_start(const mk_heap *h, char *buf, size_t cap);
// "heap free 1234, largest 1000, min 900, at start 5000" ("not checked" if the
// start check never ran). Returns the length written (snprintf semantics,
// never past `cap`).
int mk_heap_format(const mk_heap *h, char *buf, size_t cap);

// Takes a platform reading into h.
void mk_platform_heap_read(mk_heap *h);

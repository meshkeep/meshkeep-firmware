// The loop task's stack (meshkeep-spec#296). The core runs in the loop
// task, and a depot CONFIGURE goes deeper than either platform's default
// loop stack: 8 KB on the ESP32, 4 KB on the nRF52.
#pragma once

#include <stddef.h>

#ifndef MK_LOOP_STACK_BYTES
#if defined(ESP32)
#define MK_LOOP_STACK_BYTES (12 * 1024)
#else
#define MK_LOOP_STACK_BYTES (8 * 1024)
#endif
#endif

// The loop task's stack in bytes, and the least of it ever free. Call from
// the loop task.
size_t mk_loop_stack_size();
size_t mk_loop_stack_free();

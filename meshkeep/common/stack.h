// The loop task's stack (meshkeep-spec#296). The core runs in the loop
// task; the member and depot paths are deeper than either platform's
// default loop stack: 8 KB on the ESP32, 4 KB on the nRF52.
#pragma once

#include <stddef.h>

#ifndef MK_LOOP_STACK_BYTES
#if defined(MESHKEEP_PROBE) || defined(MESHKEEP_COMPANION)
// Probe and companion images run the member paths: mk_configure reaches
// about 11 KB on ESP32 and 10.7 KB on nRF52; 16 KB leaves 4 KB of margin.
// The companion stack is sized as the probe images' until measured on the
// bench (meshkeep-spec#323).
#define MK_LOOP_STACK_BYTES (16 * 1024)
#else
// Depot CONFIGURE and receive paths reach about 3.5 KB and 4.6 KB.
#define MK_LOOP_STACK_BYTES (12 * 1024)
#endif
#endif

// The loop task's stack in bytes, and the least of it ever free. Call from
// the loop task.
size_t mk_loop_stack_size();
size_t mk_loop_stack_free();

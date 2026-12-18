// Meshkeep: the loop task's stack for depots and probes (meshkeep-spec#296).
//
// ESP32: SET_LOOP_TASK_STACK_SIZE replaces the framework's weak
// getArduinoLoopTaskStackSize(). Overflow trips the stack canary and reboots.
//
// nRF52: the Adafruit core creates the loop task with a fixed 4 KB stack
// (LOOP_STACK_SZ in cores/nRF5/main.cpp) and has no setting for it, so the
// env links with -Wl,--wrap=xTaskCreate and the wrapper below raises the
// "loop" task's stack. The core's overflow check (method 1) looks only at
// task switches, and its hook does nothing in a release build.
#include "stack.h"

#include <Arduino.h>
#include <string.h>

#if defined(ESP32)

SET_LOOP_TASK_STACK_SIZE(MK_LOOP_STACK_BYTES);

size_t mk_loop_stack_size() {
  return getArduinoLoopTaskStackSize();
}

size_t mk_loop_stack_free() {
  return uxTaskGetStackHighWaterMark(NULL);  // bytes on ESP-IDF
}

#elif defined(NRF52_PLATFORM)

static size_t loop_words;

extern "C" BaseType_t __real_xTaskCreate(TaskFunction_t code, const char *const name, configSTACK_DEPTH_TYPE depth,
                                         void *params, UBaseType_t prio, TaskHandle_t *handle);

extern "C" BaseType_t __wrap_xTaskCreate(TaskFunction_t code, const char *const name, configSTACK_DEPTH_TYPE depth,
                                         void *params, UBaseType_t prio, TaskHandle_t *handle) {
  if (name != NULL && strcmp(name, "loop") == 0) {
    const size_t want = MK_LOOP_STACK_BYTES / sizeof(StackType_t);
    if (depth < want) depth = (configSTACK_DEPTH_TYPE)want;
    loop_words = depth;
  }
  return __real_xTaskCreate(code, name, depth, params, prio, handle);
}

size_t mk_loop_stack_size() {
  return loop_words * sizeof(StackType_t);  // 0: the wrap is not linked
}

size_t mk_loop_stack_free() {
  return uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);  // words on this FreeRTOS
}

#else

size_t mk_loop_stack_size() {
  return 0;
}

size_t mk_loop_stack_free() {
  return 0;
}

#endif

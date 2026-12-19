// Runs the core probe once, after upstream's setup(). meshkeep/build/rust.py
// links with -Wl,--wrap on setup's symbol, so the framework's call to setup()
// lands here and no upstream file changes. The symbol differs: the nRF52 core
// declares setup() extern "C", the ESP32 core does not. Single-threaded:
// everything runs in the loop task.
#include <Arduino.h>
#include <stdlib.h>

#include "entropy.h"
#include "probe.h"

#if !MESHKEEP_PROBE
#error "meshkeep/src is the boot probe: build it only in mk_probe_ envs"
#endif

#if defined(ESP32)
#include <bootloader_random.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#if defined(BLE_PIN_CODE)
#include <esp_bt.h>
#endif
#if defined(ENABLE_WIFI_INTERFACE)
#include <WiFi.h>
#endif
#elif defined(NRF52_PLATFORM)
#include <nrf.h>
#include <nrf_sdm.h>
#include <nrf_soc.h>
#include <unistd.h>
#else
#error "Meshkeep core: no platform glue for this board"
#endif

// Bytes left for MeshCore, BLE and WiFi when the budget is set. Provisional:
// the bench measurement settles it (core interface, open parameters).
#ifndef MESHKEEP_PROBE_DEPOT
#define MESHKEEP_PROBE_DEPOT 0
#endif

#if defined(ESP32)
static const size_t HEAP_RESERVE = 64 * 1024;
#else
static const size_t HEAP_RESERVE = 16 * 1024;
#endif

#if defined(ESP32)
#define MK_REAL_SETUP __real__Z5setupv
#define MK_WRAP_SETUP __wrap__Z5setupv
#else
#define MK_REAL_SETUP __real_setup
#define MK_WRAP_SETUP __wrap_setup
#endif

extern "C" void MK_REAL_SETUP(void);

#if defined(ESP32)
// esp_fill_random is a true RNG only while WiFi or Bluetooth is running or
// the bootloader entropy source is enabled (meshkeep-spec#228). The
// bootloader source holds the SAR ADC that battery sense also uses, so it is
// enabled only around the core's calls and draws, never for the whole run.
static bool rf_running() {
#if defined(BLE_PIN_CODE)
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED) return true;
#endif
#if defined(ENABLE_WIFI_INTERFACE)
  if (WiFi.getMode() != WIFI_MODE_NULL) return true;
#endif
  return false;
}

static int entropy_holds;
static bool entropy_forced;

static void entropy_hold() {
  if (entropy_holds++ != 0) return;
  entropy_forced = !rf_running();
  if (entropy_forced) bootloader_random_enable();
}

static void entropy_release() {
  if (--entropy_holds != 0) return;
  if (entropy_forced) {
    bootloader_random_disable();
    mk_restore_battery_adc();
    entropy_forced = false;
  }
}
#endif

static void on_random(void *, uint8_t *p, size_t n) {
#if defined(ESP32)
  entropy_hold();
  esp_fill_random(p, n);
  entropy_release();
#else
  uint8_t sd = 0;
  sd_softdevice_is_enabled(&sd);
  if (sd) {
    while (n > 0) {
      uint8_t avail = 0;
      sd_rand_application_bytes_available_get(&avail);
      if (avail == 0) continue;
      uint8_t k = avail < n ? avail : (uint8_t)n;
      if (sd_rand_application_vector_get(p, k) == NRF_SUCCESS) {
        p += k;
        n -= k;
      }
    }
    return;
  }
  NRF_RNG->CONFIG = RNG_CONFIG_DERCEN_Msk;
  NRF_RNG->TASKS_START = 1;
  while (n > 0) {
    NRF_RNG->EVENTS_VALRDY = 0;
    while (NRF_RNG->EVENTS_VALRDY == 0) {
    }
    *p++ = (uint8_t)NRF_RNG->VALUE;
    n--;
  }
  NRF_RNG->TASKS_STOP = 1;
#endif
}

// What malloc guarantees: 4 bytes on ESP-IDF 4.4, 8 on nRF52's newlib. A
// larger alignment is over-allocated, with the block's start stored just
// below the result.
#if defined(ESP32)
static const size_t MALLOC_ALIGN = 4;
#else
static const size_t MALLOC_ALIGN = 8;
#endif

static void *on_alloc(void *, size_t size, size_t align) {
  if (align <= MALLOC_ALIGN) return malloc(size);
  uint8_t *raw = (uint8_t *)malloc(size + align + sizeof(void *));
  if (raw == NULL) return NULL;
  uintptr_t p = ((uintptr_t)raw + sizeof(void *) + align - 1) & ~(uintptr_t)(align - 1);
  ((void **)p)[-1] = raw;
  return (void *)p;
}

static void on_free(void *, void *p, size_t, size_t align) {
  if (align <= MALLOC_ALIGN) {
    free(p);
  } else if (p != NULL) {
    free(((void **)p)[-1]);
  }
}

static void on_log(void *, uint8_t level, const char *msg, size_t len) {
  Serial.printf("meshkeep %u: %.*s\r\n", (unsigned)level, (int)len, msg);
}

static void on_panic(void *, const char *msg, size_t len) {
  Serial.printf("meshkeep panic: %.*s\r\n", (int)len, msg);
  Serial.flush();
#if defined(ESP32)
  esp_restart();
#else
  NVIC_SystemReset();
#endif
  for (;;) {
  }
}

static void print_line(const char *line) {
  Serial.printf("%s\r\n", line);
}

// The largest block the heap can give now.
static size_t free_heap(void) {
#if defined(ESP32)
  return heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
#else
  // newlib grows the heap with sbrk up to __HeapLimit; the tail is one block.
  extern char __HeapLimit;
  char *top = (char *)sbrk(0);
  return top < &__HeapLimit ? (size_t)(&__HeapLimit - top) : 0;
#endif
}

extern "C" void MK_WRAP_SETUP(void) {
  MK_REAL_SETUP();

  size_t avail = free_heap();
  Serial.printf("meshkeep: largest free heap block %u\r\n", (unsigned)avail);
  if (avail <= HEAP_RESERVE) {
    Serial.printf("meshkeep: heap below the %u byte reserve, core not started\r\n",
                  (unsigned)HEAP_RESERVE);
    return;
  }
  mk_platform p;
  memset(&p, 0, sizeof p);
  p.size = sizeof p;
  p.random = on_random;
  p.alloc = on_alloc;
  p.free = on_free;
  p.log = on_log;
  p.panic = on_panic;
  p.heap_budget = avail - HEAP_RESERVE;
#if defined(ESP32)
  entropy_hold();
#endif
  mk_probe_run(&p, MESHKEEP_PROBE_DEPOT, (uint64_t)millis(), print_line);
#if defined(ESP32)
  entropy_release();
#endif
}

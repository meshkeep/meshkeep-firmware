// See platform.h.
#include "platform.h"
#include "entropy.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(MK_PLATFORM_HOST)
#include <Arduino.h>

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
#error "Meshkeep platform: no platform glue for this board"
#endif
#endif

// What malloc guarantees: 4 bytes on ESP-IDF 4.4, 8 on nRF52's newlib. A
// larger alignment is over-allocated, with the block's start stored just
// below the result.
#if defined(ESP32)
static const size_t MALLOC_ALIGN = 4;
static void *raw_alloc(size_t n) {
  // PSRAM first where the board has it (Heltec V4, T3-S3), else internal.
  return heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
}
static void *raw_realloc(void *p, size_t n) {
  return heap_caps_realloc_prefer(p, n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_8BIT);
}
#else
static const size_t MALLOC_ALIGN = 8;
static void *raw_alloc(size_t n) {
  return malloc(n);
}
static void *raw_realloc(void *p, size_t n) {
  return realloc(p, n);
}
#endif

void *mk_platform_alloc(void *, size_t size, size_t align) {
  if (align <= MALLOC_ALIGN) return raw_alloc(size);
  uint8_t *raw = (uint8_t *)raw_alloc(size + align + sizeof(void *));
  if (raw == NULL) return NULL;
  uintptr_t p = ((uintptr_t)raw + sizeof(void *) + align - 1) & ~(uintptr_t)(align - 1);
  ((void **)p)[-1] = raw;
  return (void *)p;
}

void *mk_platform_realloc(void *, void *p, size_t old_size, size_t align, size_t new_size) {
  if (p == NULL) return mk_platform_alloc(NULL, new_size, align);
  if (align <= MALLOC_ALIGN) return raw_realloc(p, new_size);
  uint8_t *raw = (uint8_t *)raw_alloc(new_size + align + sizeof(void *));
  if (raw == NULL) return NULL;
  uintptr_t np = ((uintptr_t)raw + sizeof(void *) + align - 1) & ~(uintptr_t)(align - 1);
  ((void **)np)[-1] = raw;
  size_t keep = old_size < new_size ? old_size : new_size;
  if (keep > 0) memcpy((void *)np, p, keep);
  free(((void **)p)[-1]);
  return (void *)np;
}

void mk_platform_free(void *, void *p, size_t, size_t align) {
  if (align <= MALLOC_ALIGN) {
    free(p);
  } else if (p != NULL) {
    free(((void **)p)[-1]);
  }
}

#if defined(MK_PLATFORM_HOST)

// Host build: the aligned allocator and heap figures, for meshkeep/test.

void mk_platform_log(void *, uint8_t level, const char *msg, size_t len) {
  if (level <= 3) printf("meshkeep: %.*s\n", (int)len, msg);
}

#else

// ---- Time ----

uint64_t mk_platform_mono_ms() {
  static uint32_t last;
  static uint64_t high;
  uint32_t m = millis();
  if (m < last) high += 1ULL << 32;
  last = m;
  return high | m;
}

// ---- Platform callbacks ----

#if defined(ESP32)
// Whether ESP32 RF is running, so esp_fill_random is a true RNG without the
// bootloader entropy source. The depot's WiFi manager defines the same
// symbol and wins at link time; companion, probe and other builds use this
// default: BLE or the WiFi station interface when compiled in.
__attribute__((weak)) bool mkw_rf_on() {
#if defined(BLE_PIN_CODE)
  if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED) return true;
#endif
#if defined(ENABLE_WIFI_INTERFACE)
  if (WiFi.getMode() != WIFI_MODE_NULL) return true;
#endif
  return false;
}
#endif

void mk_platform_random(void *, uint8_t *p, size_t n) {
#if defined(ESP32)
  // esp_fill_random is a true RNG only while RF or the bootloader entropy
  // source is on (meshkeep-spec#228). The source must not run beside the
  // radio. It holds the SAR ADC, which battery sense also uses, so it is on
  // only for each draw when RF is not running.
  bool rf = mkw_rf_on();
  if (!rf) bootloader_random_enable();
  esp_fill_random(p, n);
  if (!rf) {
    bootloader_random_disable();
    mk_restore_battery_adc();
  }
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
  NRF_RNG->CONFIG = RNG_CONFIG_DERCEN_Msk;  // bias correction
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

void mk_platform_log(void *, uint8_t level, const char *msg, size_t len) {
  if (level <= 3) Serial.printf("meshkeep: %.*s\r\n", (int)len, msg);
}

void mk_platform_reboot() {
  Serial.flush();
#if defined(ESP32)
  esp_restart();
#else
  NVIC_SystemReset();
#endif
  for (;;) {
  }
}

void mk_platform_panic(void *, const char *msg, size_t len) {
  Serial.printf("meshkeep: panic: %.*s\r\n", (int)len, msg);
  mk_platform_reboot();
}

void mk_platform_entropy_begin() {
#if defined(ESP32)
  // Entropy before mk_init (meshkeep-spec#228). The first draw's own bracket
  // turns it off again; mk_platform_random re-enables it around every draw.
  bootloader_random_enable();
#endif
}

void mk_platform_entropy_end() {
#if defined(ESP32)
  bootloader_random_disable();
  mk_restore_battery_adc();
#endif
}

// Bytes free on the heap now.
static size_t free_heap() {
#if defined(ESP32)
  return heap_caps_get_free_size(MALLOC_CAP_8BIT);  // PSRAM included where present
#else
  // newlib grows the heap with sbrk up to __HeapLimit.
  extern char __HeapLimit;
  char *top = (char *)sbrk(0);
  return top < &__HeapLimit ? (size_t)(&__HeapLimit - top) : 0;
#endif
}

void mk_platform_heap_read(mk_heap *h) {
  size_t f = free_heap();
#if defined(ESP32)
  mk_heap_note(h, f, heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
  h->min_free = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
#else
  mk_heap_note(h, f, f);
#endif
}

#endif  // MK_PLATFORM_HOST

// ---- Heap figures ----

void mk_heap_init(mk_heap *h) {
  h->free_now = 0;
  h->largest = 0;
  h->min_free = (size_t)-1;
  h->start_free = (size_t)-1;
}

void mk_heap_note(mk_heap *h, size_t free_now, size_t largest) {
  h->free_now = free_now;
  h->largest = largest;
  if (free_now < h->min_free) h->min_free = free_now;
}

int mk_heap_start(const mk_heap *h, char *buf, size_t cap) {
  if (h->start_free == (size_t)-1) return snprintf(buf, cap, "not checked");
  return snprintf(buf, cap, "%lu", (unsigned long)h->start_free);
}

int mk_heap_format(const mk_heap *h, char *buf, size_t cap) {
  char start[24];
  mk_heap_start(h, start, sizeof start);
  size_t min_free = h->min_free < h->free_now ? h->min_free : h->free_now;
  return snprintf(buf, cap, "heap free %lu, largest %lu, min %lu, at start %s", (unsigned long)h->free_now,
                  (unsigned long)h->largest, (unsigned long)min_free, start);
}

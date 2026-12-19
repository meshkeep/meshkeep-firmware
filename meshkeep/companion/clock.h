/* Companion clock glue: whether MeshCore's RTC counts as set, and the
 * forwards-only RTC update after SET_CLOCK. Plain C++11, no Arduino.
 * Host-tested by meshkeep/test/companion_test.cpp. */
#pragma once

#include <stdint.h>

/* Returns 1 when the RTC counts as set: the wrapper saw setCurrentTime
 * since boot (`saw_set`), or the RTC reads strictly later than the image's
 * build time. Otherwise the firmware passes unix_s 0 (companion protocol,
 * SET_CLOCK). */
int mk_clock_rtc_counts(uint32_t rtc_now, uint32_t build_unix, int saw_set);

/* Returns the new RTC value when the time taken from mk_clock_take is
 * strictly later than rtc_now, else 0 for no change. MeshCore's RTC moves
 * forwards only (companion protocol, SET_CLOCK). */
uint32_t mk_clock_forward(uint32_t rtc_now, uint32_t taken);

/* Companion clock glue: whether MeshCore's RTC counts as set, and the
 * forwards-only RTC update after SET_CLOCK. Plain C++11, no Arduino.
 * Host-tested by meshkeep/test/companion_test.cpp. */
#pragma once

#include <stdint.h>

/* Returns 1 when the RTC counts as set: the wrapper saw setCurrentTime
 * since the companion started watching it (`saw_set`, see mk_clock_sets),
 * or the RTC reads strictly later than the image's build time. Otherwise the firmware passes unix_s 0 (companion protocol,
 * SET_CLOCK). */
int mk_clock_rtc_counts(uint32_t rtc_now, uint32_t build_unix, int saw_set);

/* Which setCurrentTime calls count as setting the RTC (MkRtc). MeshCore's
 * begin() moves the RTC to the newest contact's time plus one second, which
 * is only a lower bound and on a bench board can be years old, so a set
 * counts only once the companion watches the RTC, after begin() (spec #343).
 * Zero-initialise. */
struct mk_clock_sets {
  uint8_t watching;
  uint8_t saw_set;
};

/* From now on a setCurrentTime counts. */
void mk_clock_sets_watch(struct mk_clock_sets *s);

/* A setCurrentTime call. */
void mk_clock_sets_note(struct mk_clock_sets *s);

/* Returns the new RTC value when the time taken from mk_clock_take is
 * strictly later than rtc_now, else 0 for no change. MeshCore's RTC moves
 * forwards only (companion protocol, SET_CLOCK). */
uint32_t mk_clock_forward(uint32_t rtc_now, uint32_t taken);

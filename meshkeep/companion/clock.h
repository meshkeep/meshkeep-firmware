/* Companion clock glue: whether MeshCore's RTC counts as set, and the
 * forwards-only RTC update after SET_CLOCK. Plain C++11, no Arduino.
 * Host-tested by meshkeep/test/companion_test.cpp. */
#pragma once

#include <stdint.h>

/* Returns 1 when the RTC counts as set: a set during this boot by the
 * phone (SET_CLOCK or the stock time-set command) or by a GPS fix
 * (`saw_set` or `gps_set`, see mk_clock_sets). Any value MeshCore restores
 * or derives at boot, from contacts or any other source, is unknown
 * whatever its date, and the firmware passes unix_s 0 (companion protocol,
 * SET_CLOCK). */
int mk_clock_rtc_counts(uint32_t rtc_now, int trusted);

/* Which setCurrentTime calls count as setting the RTC (MkRtc). MeshCore's
 * begin() moves the RTC to the newest contact's time plus one second, which
 * is only a lower bound and can be older or newer than the image build, so
 * a wrapper set counts only once the companion watches the RTC, after
 * begin() (spec #343). A GPS fix writes the board RTC directly and is noted
 * separately. Zero-initialise. */
struct mk_clock_sets {
  uint8_t watching;
  uint8_t saw_set;
  uint8_t gps_set;
  uint8_t changed;
};

/* From now on a wrapper setCurrentTime counts. */
void mk_clock_sets_watch(struct mk_clock_sets *s);

/* A setCurrentTime call before the companion watches does not count. */
void mk_clock_sets_note(struct mk_clock_sets *s);

/* A GPS fix set the RTC during this boot. */
void mk_clock_sets_note_gps(struct mk_clock_sets *s);

/* One sensors.loop pass of GPS clock trust. Returns 1 only when the
 * provider's waitingTimeSync fell from 1 to 0, meaning a GPS fix set the
 * clock. RTC movement with no fix does not count. */
int mk_clock_gps_fix(int was_waiting, int waiting);

/* A trusted set happened since the last call: the core must tick straight
 * away so waiting messages are re-checked with the new clock. Clears it. */
int mk_clock_sets_take_change(struct mk_clock_sets *s);

/* Returns the new RTC value when the time taken from mk_clock_take is
 * strictly later than rtc_now, else 0 for no change. MeshCore's RTC moves
 * forwards only (companion protocol, SET_CLOCK). */
uint32_t mk_clock_forward(uint32_t rtc_now, uint32_t taken);

#include "clock.h"

int mk_clock_rtc_counts(uint32_t rtc_now, int trusted) {
  return (trusted && rtc_now != 0) ? 1 : 0;
}

uint32_t mk_clock_forward(uint32_t rtc_now, uint32_t taken) {
  return taken > rtc_now ? taken : 0;
}

void mk_clock_sets_watch(struct mk_clock_sets *s) {
  s->watching = 1;
}

void mk_clock_sets_note(struct mk_clock_sets *s) {
  if (s->watching) {
    s->saw_set = 1;
    s->changed = 1;
  }
}

void mk_clock_sets_note_gps(struct mk_clock_sets *s) {
  s->gps_set = 1;
  s->changed = 1;
}

int mk_clock_gps_fix(int was_waiting, int waiting) {
  return (was_waiting && !waiting) ? 1 : 0;
}

int mk_clock_sets_take_change(struct mk_clock_sets *s) {
  int changed = s->changed != 0;
  s->changed = 0;
  return changed;
}

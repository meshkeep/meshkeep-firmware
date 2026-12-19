#include "clock.h"

int mk_clock_rtc_counts(uint32_t rtc_now, uint32_t build_unix, int saw_set) {
  return (saw_set || rtc_now > build_unix) ? 1 : 0;
}

uint32_t mk_clock_forward(uint32_t rtc_now, uint32_t taken) {
  return taken > rtc_now ? taken : 0;
}

void mk_clock_sets_watch(struct mk_clock_sets *s) {
  s->watching = 1;
}

void mk_clock_sets_note(struct mk_clock_sets *s) {
  if (s->watching) s->saw_set = 1;
}

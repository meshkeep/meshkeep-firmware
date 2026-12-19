#include "clock.h"

int mk_clock_rtc_counts(uint32_t rtc_now, uint32_t build_unix, int saw_set) {
  return (saw_set || rtc_now > build_unix) ? 1 : 0;
}

uint32_t mk_clock_forward(uint32_t rtc_now, uint32_t taken) {
  return taken > rtc_now ? taken : 0;
}
